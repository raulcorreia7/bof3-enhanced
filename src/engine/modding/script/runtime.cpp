#include "engine/modding/script/runtime.h"

#include "engine/modding/script/vm.h"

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
    : m_data_stage(std::move(other.m_data_stage)), m_rules(std::move(other.m_rules)),
      m_mods(std::move(other.m_mods)), m_table_apis(std::move(other.m_table_apis)),
      m_merged_rows(std::move(other.m_merged_rows)),
      m_registered_ids(std::move(other.m_registered_ids)), m_in_func(std::move(other.m_in_func)),
      m_snapshot(std::move(other.m_snapshot)),
      m_remote_interfaces(std::move(other.m_remote_interfaces)),
      m_commands(std::move(other.m_commands)),
      m_reload_host_callback(std::move(other.m_reload_host_callback)), m_tick(other.m_tick),
      m_emit_depth(other.m_emit_depth), m_dispatch_dirty(other.m_dispatch_dirty)
{
    if (!m_data_stage)
    {
        m_data_stage = std::make_unique<DataStageState>();
    }
    if (!m_rules)
    {
        m_rules = std::make_unique<RulePipelineRegistry>();
    }
    if (!m_snapshot)
    {
        m_snapshot = std::make_shared<DispatchSnapshot>();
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
        m_registered_ids = std::move(other.m_registered_ids);
        m_in_func = std::move(other.m_in_func);
        m_snapshot = std::move(other.m_snapshot);
        m_data_stage = std::move(other.m_data_stage);
        m_rules = std::move(other.m_rules);
        m_remote_interfaces = std::move(other.m_remote_interfaces);
        m_commands = std::move(other.m_commands);
        m_reload_host_callback = std::move(other.m_reload_host_callback);
        m_tick = other.m_tick;
        if (!m_data_stage)
        {
            m_data_stage = std::make_unique<DataStageState>();
        }
        if (!m_rules)
        {
            m_rules = std::make_unique<RulePipelineRegistry>();
        }
        if (!m_snapshot)
        {
            m_snapshot = std::make_shared<DispatchSnapshot>();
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
            mod.vm->SetExportQueryCallback([this](std::string_view target, std::string_view name)
                                           { return HasModExport(target, name); });
            mod.vm->SetExportListCallback([this](std::string_view target)
                                          { return ListModExports(target); });
            mod.vm->SetRemoteCallbacks(
                [this](std::string_view owner, std::string_view name,
                       std::vector<std::string> methods)
                { return RegisterRemoteInterface(owner, name, std::move(methods)); },
                [this](std::string_view owner, std::string_view name)
                { return RemoveRemoteInterface(owner, name); },
                [this](std::string_view name, std::string_view fn_name, std::string_view args)
                { return CallRemote(name, fn_name, args); },
                [this] { return ListRemoteInterfaces(); });
            mod.vm->SetCommandCallbacks(
                [this](std::string_view owner, std::string_view name, std::string_view help)
                { return RegisterCommand(owner, name, help); },
                [this](std::string_view owner, std::string_view name)
                { return RemoveCommand(owner, name); },
                [this](std::string_view name, std::string_view param)
                { return ExecuteCommand(name, param); }, [this] { return ListCommands(); });
            mod.vm->SetReloadCallback([this](std::string_view id) { return LiveReload(id); });
            mod.vm->SetRuleRegistry(m_rules.get());
        }
    }
}

void ModScriptRuntime::CleanupModRegistries(std::string_view mod_id)
{
    if (m_rules)
    {
        (void)m_rules->RemoveByOwner(mod_id);
    }
    std::erase_if(m_remote_interfaces,
                  [mod_id](const auto& entry) { return entry.second.owner == mod_id; });
    std::erase_if(m_commands, [mod_id](const auto& entry) { return entry.second.owner == mod_id; });
}

std::expected<void, std::string>
ModScriptRuntime::RegisterRemoteInterface(std::string_view owner, std::string_view name,
                                          std::vector<std::string> methods)
{
    if (name.empty())
    {
        return std::unexpected("remote interface name cannot be empty");
    }
    if (const auto it = m_remote_interfaces.find(name); it != m_remote_interfaces.end())
    {
        if (!it->second.owner.empty() && it->second.owner != owner)
        {
            return std::unexpected(std::format("remote interface '{}' is already owned by '{}'",
                                               name, it->second.owner));
        }
        it->second.owner = std::string(owner);
        it->second.methods = std::move(methods);
        return {};
    }
    m_remote_interfaces.emplace(
        std::string(name),
        RemoteRegistration{.owner = std::string(owner), .methods = std::move(methods)});
    return {};
}

bool ModScriptRuntime::RemoveRemoteInterface(std::string_view owner, std::string_view name)
{
    const auto it = m_remote_interfaces.find(name);
    if (it == m_remote_interfaces.end())
    {
        return false;
    }
    if (!owner.empty() && !it->second.owner.empty() && it->second.owner != owner)
    {
        return false;
    }
    m_remote_interfaces.erase(it);
    return true;
}

std::expected<std::string, std::string>
ModScriptRuntime::CallRemote(std::string_view interface_name, std::string_view fn_name,
                             std::string_view encoded_args) const
{
    const auto it = m_remote_interfaces.find(interface_name);
    if (it == m_remote_interfaces.end())
    {
        return std::unexpected(std::format("remote interface '{}' not found", interface_name));
    }
    Vm* target = FindVm(it->second.owner);
    if (target == nullptr || target->Disabled())
    {
        return std::unexpected(std::format("remote interface '{}' owner '{}' is unavailable",
                                           interface_name, it->second.owner));
    }
    return target->InvokeRemoteMethod(interface_name, fn_name, encoded_args);
}

std::vector<RemoteInterfaceDescriptor> ModScriptRuntime::ListRemoteInterfaces() const
{
    std::vector<RemoteInterfaceDescriptor> out;
    out.reserve(m_remote_interfaces.size());
    for (const auto& [name, reg] : m_remote_interfaces)
    {
        out.push_back(RemoteInterfaceDescriptor{.name = name, .methods = reg.methods});
    }
    return out;
}

std::expected<void, std::string> ModScriptRuntime::RegisterCommand(std::string_view owner,
                                                                   std::string_view name,
                                                                   std::string_view help)
{
    if (name.empty())
    {
        return std::unexpected("command name cannot be empty");
    }
    if (const auto it = m_commands.find(name); it != m_commands.end())
    {
        if (!it->second.owner.empty() && it->second.owner != owner)
        {
            return std::unexpected(
                std::format("command '{}' is already owned by '{}'", name, it->second.owner));
        }
        it->second.owner = std::string(owner);
        it->second.help = std::string(help);
        return {};
    }
    m_commands.emplace(std::string(name), CommandRegistration{
                                              .owner = std::string(owner),
                                              .help = std::string(help),
                                          });
    return {};
}

bool ModScriptRuntime::RemoveCommand(std::string_view owner, std::string_view name)
{
    const auto it = m_commands.find(name);
    if (it == m_commands.end())
    {
        return false;
    }
    if (!owner.empty() && !it->second.owner.empty() && it->second.owner != owner)
    {
        return false;
    }
    m_commands.erase(it);
    return true;
}

std::expected<std::string, std::string>
ModScriptRuntime::ExecuteCommand(std::string_view name, std::string_view parameter) const
{
    const auto it = m_commands.find(name);
    if (it == m_commands.end())
    {
        return std::unexpected(std::format("command '{}' not found", name));
    }
    Vm* target = FindVm(it->second.owner);
    if (target == nullptr || target->Disabled())
    {
        return std::unexpected(
            std::format("command '{}' owner '{}' is unavailable", name, it->second.owner));
    }
    return target->InvokeCommand(name, parameter);
}

std::vector<RegisteredCommandDescriptor> ModScriptRuntime::ListCommands() const
{
    std::vector<RegisteredCommandDescriptor> out;
    out.reserve(m_commands.size());
    for (const auto& [name, reg] : m_commands)
    {
        out.push_back(RegisteredCommandDescriptor{
            .name = name,
            .help = reg.help,
            .owner = reg.owner,
        });
    }
    return out;
}

void ModScriptRuntime::Tick(std::uint64_t tick)
{
    m_tick = tick;
    for (LoadedMod& mod : m_mods)
    {
        if (mod.vm && !mod.vm->Disabled())
        {
            mod.vm->Tick(tick);
        }
    }
}

void ModScriptRuntime::CollectStorage(Storage& entries) const
{
    for (const auto& mod : m_mods)
    {
        if (!mod.vm)
        {
            continue;
        }
        auto data = mod.vm->SerializeStorage();
        if (data.empty())
        {
            entries.erase(mod.id);
        }
        else
        {
            entries.insert_or_assign(mod.id, std::move(data));
        }
    }
}

bool ModScriptRuntime::RestoreStorage(const Storage& entries)
{
    std::vector<std::pair<Vm*, std::string>> previous;
    previous.reserve(m_mods.size());
    for (const auto& mod : m_mods)
    {
        if (!mod.vm)
        {
            continue;
        }
        previous.emplace_back(mod.vm.get(), mod.vm->SerializeStorage());
        const auto it = entries.find(mod.id);
        if (!mod.vm->RestoreStorage(it == entries.end() ? std::string_view{}
                                                        : std::string_view(it->second)))
        {
            for (const auto& [target, storage] : previous)
            {
                (void)target->RestoreStorage(storage);
            }
            return false;
        }
    }
    return true;
}

template <typename Invoke> void ModScriptRuntime::DispatchLifecycle(Invoke invoke)
{
    for (LoadedMod& mod : m_mods)
    {
        if (!mod.vm || mod.vm->Disabled())
        {
            continue;
        }
        // The VM logs transaction errors. Free names if this call exhausts its failure budget.
        if (!invoke(*mod.vm) && mod.vm->Disabled())
        {
            CleanupModRegistries(mod.id);
        }
    }
}

void ModScriptRuntime::DispatchOnInit()
{
    DispatchLifecycle([](Vm& vm) { return vm.InvokeOnInit(); });
}

void ModScriptRuntime::DispatchOnLoad()
{
    DispatchLifecycle([](Vm& vm) { return vm.InvokeOnLoad(); });
}

void ModScriptRuntime::DispatchConfigurationChanged(const ConfigurationChangeEvent& event)
{
    DispatchLifecycle([&event](Vm& vm) { return vm.InvokeOnConfigurationChanged(event); });
}

std::expected<void, std::string> ModScriptRuntime::LoadedMod::RunControl() const
{
    if (!vm || control_source.empty())
    {
        return {};
    }
    return vm->RunStageChunk(id + "/control.luau", control_source, "control");
}

void ModScriptRuntime::SetReloadHostCallback(ReloadHostCallback callback)
{
    m_reload_host_callback = std::move(callback);
}

std::expected<void, std::string> ModScriptRuntime::LiveReload(std::string_view id)
{
    if (m_reload_host_callback)
    {
        return m_reload_host_callback(id);
    }
    if (!id.empty())
    {
        const auto it = std::ranges::find(m_mods, id, &LoadedMod::id);
        if (it == m_mods.end() || !it->vm)
        {
            return std::unexpected(std::format("mod '{}' is not loaded", id));
        }
        it->vm->ClearLiveRegistrations();
        CleanupModRegistries(it->id);
        if (auto res = it->RunControl(); !res)
        {
            return res;
        }
        RebuildDispatchTable();
        RebuildTableCache();
        return {};
    }
    for (LoadedMod& mod : m_mods)
    {
        if (!mod.vm)
        {
            continue;
        }
        mod.vm->ClearLiveRegistrations();
        CleanupModRegistries(mod.id);
    }
    for (LoadedMod& mod : m_mods)
    {
        if (auto res = mod.RunControl(); !res)
        {
            return res;
        }
    }
    RebuildDispatchTable();
    RebuildTableCache();
    return {};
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

bool ModScriptRuntime::HasModExport(std::string_view target_id, std::string_view name) const
{
    const Vm* target = FindVm(target_id);
    return target != nullptr && !target->Disabled() && target->HasExport(name);
}

std::vector<std::string> ModScriptRuntime::ListModExports(std::string_view target_id) const
{
    const Vm* target = FindVm(target_id);
    if (target == nullptr || target->Disabled())
    {
        return {};
    }
    return target->ListExports();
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
    (*vm)->SetOwnerId(request.id);
    RegisterTableSpecs(request.config.specs);
    (*vm)->SetCustomEventCallback([this](std::string_view event, std::string_view payload)
                                  { EmitCustom(event, payload); });
    (*vm)->SetHooksChangedCallback([this] { m_dispatch_dirty = true; });
    (*vm)->SetRuntimeQueriesCallback([this] { return LoadedMods(); });
    (*vm)->SetExportCallCallback(
        [this](std::string_view target, std::string_view name, std::string_view args)
        { return CallModExport(target, name, args); });
    (*vm)->SetExportQueryCallback([this](std::string_view target, std::string_view name)
                                  { return HasModExport(target, name); });
    (*vm)->SetExportListCallback([this](std::string_view target)
                                 { return ListModExports(target); });
    (*vm)->SetRemoteCallbacks(
        [this](std::string_view owner, std::string_view name, std::vector<std::string> methods)
        { return RegisterRemoteInterface(owner, name, std::move(methods)); },
        [this](std::string_view owner, std::string_view name)
        { return RemoveRemoteInterface(owner, name); },
        [this](std::string_view name, std::string_view fn_name, std::string_view args)
        { return CallRemote(name, fn_name, args); }, [this] { return ListRemoteInterfaces(); });
    (*vm)->SetCommandCallbacks(
        [this](std::string_view owner, std::string_view name, std::string_view help)
        { return RegisterCommand(owner, name, help); },
        [this](std::string_view owner, std::string_view name)
        { return RemoveCommand(owner, name); },
        [this](std::string_view name, std::string_view param)
        { return ExecuteCommand(name, param); }, [this] { return ListCommands(); });
    (*vm)->SetReloadCallback([this](std::string_view id) { return LiveReload(id); });
    (*vm)->SetDataStage(m_data_stage.get(), "data");
    (*vm)->SetRuleRegistry(m_rules.get());
    return std::move(*vm);
}

namespace
{

std::expected<void, std::string> RunAllDataPasses(Vm& vm, const ModLoadRequest& request,
                                                  DataStageState& stage)
{
    const bool prev_frozen = stage.frozen;
    const auto snapshot = stage.graph.TakeSnapshot();
    stage.frozen = false;
    const auto fail = [&](std::expected<void, std::string> err)
    {
        stage.graph.RestoreSnapshot(snapshot);
        stage.frozen = prev_frozen;
        vm.ClearDataOverrides();
        return err;
    };
    if (!request.settings_source.empty())
    {
        if (auto res = vm.RunStageChunk(request.id + "/settings.luau", request.settings_source,
                                        "settings");
            !res)
        {
            return fail(std::move(res));
        }
    }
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

std::expected<std::unique_ptr<Vm>, std::string>
ModScriptRuntime::BuildInitializedModVm(const ModLoadRequest& request)
{
    std::string error;
    auto vm = CreateConfiguredVm(request, error);
    if (!vm)
    {
        return std::unexpected(std::move(error));
    }
    const auto snapshot = m_data_stage->graph.TakeSnapshot();
    const bool prev_frozen = m_data_stage->frozen;
    if (auto data_res = RunAllDataPasses(*vm, request, *m_data_stage); !data_res)
    {
        return std::unexpected(std::move(data_res.error()));
    }
    m_data_stage->graph.CaptureBaseSnapshot();
    m_data_stage->frozen = true;
    if (!request.control_source.empty())
    {
        if (auto loaded =
                vm->RunStageChunk(request.id + "/control.luau", request.control_source, "control");
            !loaded)
        {
            CleanupModRegistries(request.id);
            m_data_stage->graph.RestoreSnapshot(snapshot);
            m_data_stage->frozen = prev_frozen;
            return std::unexpected(std::move(loaded.error()));
        }
    }
    return vm;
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
    auto vm = BuildInitializedModVm(request);
    if (!vm)
    {
        return std::unexpected(std::move(vm.error()));
    }
    m_mods.push_back(LoadedMod{
        .id = std::move(request.id),
        .version = std::move(request.version),
        .control_source = std::move(request.control_source),
        .settings_source = std::move(request.settings_source),
        .data_source = std::move(request.data_source),
        .data_updates_source = std::move(request.data_updates_source),
        .data_final_fixes_source = std::move(request.data_final_fixes_source),
        .vm = std::move(*vm),
    });
    RebindCustomEmitters();
    RebuildDispatchTable();
    RebuildTableCache();
    return {};
}

bool ModScriptRuntime::NeedsFullReload(const ModLoadRequest& request) const
{
    const auto it = std::ranges::find(m_mods, request.id, &LoadedMod::id);
    if (it == m_mods.end())
    {
        return false;
    }
    return it->settings_source != request.settings_source ||
           it->data_source != request.data_source ||
           it->data_updates_source != request.data_updates_source ||
           it->data_final_fixes_source != request.data_final_fixes_source;
}

std::expected<void, std::string> ModScriptRuntime::ReloadMod(ModLoadRequest request)
{
    const auto it = std::ranges::find(m_mods, request.id, &LoadedMod::id);
    if (it == m_mods.end())
    {
        return AddMod(std::move(request));
    }
    if (NeedsFullReload(request))
    {
        return std::unexpected("data stage changed; full reload required");
    }
    // Fast path: only control.luau changed. Keep m_data_stage frozen and swap only control.
    const std::string old_version = it->version;
    const std::string mod_id = it->id;
    std::string error;
    auto vm = CreateConfiguredVm(request, error);
    if (!vm)
    {
        return std::unexpected(std::move(error));
    }
    if (it->vm)
    {
        vm->CopyDataOverridesFrom(*it->vm);
        it->vm->ClearLiveRegistrations();
    }
    CleanupModRegistries(mod_id);
    if (!request.control_source.empty())
    {
        if (auto loaded =
                vm->RunStageChunk(request.id + "/control.luau", request.control_source, "control");
            !loaded)
        {
            CleanupModRegistries(mod_id);
            if (auto restored = it->RunControl(); !restored)
            {
                return std::unexpected(
                    std::format("{} (rollback failed: {})", loaded.error(), restored.error()));
            }
            return std::unexpected(std::move(loaded.error()));
        }
    }
    const std::string new_version = request.version;
    it->version = std::move(request.version);
    it->control_source = std::move(request.control_source);
    it->vm = std::move(vm);
    RebindCustomEmitters();
    RebuildDispatchTable();
    RebuildTableCache();
    if (old_version != new_version)
    {
        ConfigurationChangeEvent ev{};
        ev.mod_changes.emplace(mod_id, ModVersionChange{
                                           .old_version = old_version,
                                           .new_version = new_version,
                                       });
        DispatchConfigurationChanged(ev);
    }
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
        const auto snapshot = data_stage.graph.TakeSnapshot();
        auto res = entry.vm->RunStageChunk(entry.request.id + "/" + pass.file, source, pass.stage);
        if (!res)
        {
            data_stage.graph.RestoreSnapshot(snapshot);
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
            control_sources.emplace_back(entry.request.id, entry.request.control_source);
        }
        loaded_mods.push_back(typename ModVec::value_type{
            .id = std::move(entry.request.id),
            .version = std::move(entry.request.version),
            .control_source = std::move(entry.request.control_source),
            .settings_source = std::move(entry.request.settings_source),
            .data_source = std::move(entry.request.data_source),
            .data_updates_source = std::move(entry.request.data_updates_source),
            .data_final_fixes_source = std::move(entry.request.data_final_fixes_source),
            .vm = std::move(entry.vm),
        });
    }
}

std::vector<ModLoadError> ModScriptRuntime::LoadAll(std::vector<ModLoadRequest> requests)
{
    Clear();
    std::vector<ModLoadError> errors;
    auto staged = StageRequests(std::move(requests), errors,
                                [this](const ModLoadRequest& req, std::string& err)
                                { return CreateConfiguredVm(req, err); });
    constexpr std::array<DataStagePass, 4> kPasses{
        DataStagePass{"settings", "settings.luau", &ModLoadRequest::settings_source},
        DataStagePass{"data", "data.luau", &ModLoadRequest::data_source},
        DataStagePass{"data-updates", "data-updates.luau", &ModLoadRequest::data_updates_source},
        DataStagePass{"data-final-fixes", "data-final-fixes.luau",
                      &ModLoadRequest::data_final_fixes_source},
    };
    for (const auto& pass : kPasses)
    {
        RunDataStagePass(pass, staged, *m_data_stage, errors);
    }
    m_data_stage->graph.CaptureBaseSnapshot();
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
            CleanupModRegistries(id);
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
    const std::string owned_id = it->id;
    m_mods.erase(it);
    CleanupModRegistries(owned_id);
    RebuildDispatchTable();
    RebuildTableCache();
    return true;
}

void ModScriptRuntime::Clear()
{
    m_mods.clear();
    m_merged_rows.clear();
    m_in_func.clear();
    m_remote_interfaces.clear();
    m_commands.clear();
    m_tick = 0U;
    if (m_rules)
    {
        m_rules->Clear();
    }
    else
    {
        m_rules = std::make_unique<RulePipelineRegistry>();
    }
    m_snapshot = std::make_shared<DispatchSnapshot>();
    m_dispatch_dirty = false;
    if (!m_data_stage)
    {
        m_data_stage = std::make_unique<DataStageState>();
    }
    else
    {
        m_data_stage->graph.Clear();
        m_data_stage->frozen = false;
    }
}

int ModScriptRuntime::LookupOrRegisterId(std::string_view api)
{
    if (const auto it = m_registered_ids.find(api); it != m_registered_ids.end())
    {
        return it->second;
    }
    const int id = static_cast<int>(m_registered_ids.size());
    m_registered_ids.emplace(std::string(api), id);
    if (m_in_func.size() <= static_cast<std::size_t>(id))
    {
        m_in_func.resize(static_cast<std::size_t>(id) + 1U, 0U);
    }
    return id;
}

int ModScriptRuntime::ResolveHookId(std::string_view api)
{
    const int id = LookupOrRegisterId(api);
    if (m_snapshot && static_cast<std::size_t>(id) >= m_snapshot->by_id.size())
    {
        m_dispatch_dirty = true;
    }
    return id;
}

std::shared_ptr<const ModScriptRuntime::DispatchSnapshot> ModScriptRuntime::ActiveSnapshot()
{
    if (m_dispatch_dirty && m_emit_depth == 0U)
    {
        RebuildDispatchTable();
    }
    return m_snapshot;
}

std::int64_t ModScriptRuntime::FilterById(int hook_id, std::string_view api, std::int64_t value,
                                          std::span<const std::int64_t> args, std::int64_t min,
                                          std::int64_t max)
{
    const auto snap = ActiveSnapshot();
    if (!snap || hook_id < 0 || static_cast<std::size_t>(hook_id) >= snap->by_id.size())
    {
        return value;
    }
    const auto& filters = snap->by_id[static_cast<std::size_t>(hook_id)].filters;
    if (filters.empty())
    {
        return value;
    }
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

std::int64_t ModScriptRuntime::Filter(std::string_view api, std::int64_t value,
                                      std::span<const std::int64_t> args, std::int64_t min,
                                      std::int64_t max)
{
    const auto snap = ActiveSnapshot();
    if (!snap)
    {
        return value;
    }
    const auto it = snap->api_to_id.find(api);
    if (it == snap->api_to_id.end())
    {
        return value;
    }
    const auto& filters = snap->by_id[static_cast<std::size_t>(it->second)].filters;
    if (filters.empty())
    {
        return value;
    }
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

bool ModScriptRuntime::NotifyById(int hook_id, std::string_view api,
                                  std::span<const std::int64_t> args, bool allow_cancel)
{
    const auto snap = ActiveSnapshot();
    bool cancelled = false;
    if (snap && hook_id >= 0 && static_cast<std::size_t>(hook_id) < snap->by_id.size())
    {
        const auto& events = snap->by_id[static_cast<std::size_t>(hook_id)].events;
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
    }
    if (api == "frame" && std::ranges::any_of(m_mods, [](const LoadedMod& mod)
                                              { return mod.vm && mod.vm->HasNthTickListeners(); }))
    {
        Tick(m_tick + 1U);
    }
    return cancelled;
}

bool ModScriptRuntime::Notify(std::string_view api, std::span<const std::int64_t> args,
                              bool allow_cancel)
{
    const auto snap = ActiveSnapshot();
    bool cancelled = false;
    if (snap)
    {
        if (const auto it = snap->api_to_id.find(api); it != snap->api_to_id.end())
        {
            const auto& events = snap->by_id[static_cast<std::size_t>(it->second)].events;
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
        }
    }
    if (api == "frame" && std::ranges::any_of(m_mods, [](const LoadedMod& mod)
                                              { return mod.vm && mod.vm->HasNthTickListeners(); }))
    {
        Tick(m_tick + 1U);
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

FuncCallResult ModScriptRuntime::RunFuncReplace(const HookDispatchSlot& slot, std::string_view api,
                                                std::span<const std::int64_t> args,
                                                const OriginalFunc& original)
{
    std::vector<Vm*> replacers;
    replacers.reserve(slot.func_replace.size());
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
    bool chain_invoked = false;
    std::int32_t chain_value = 0;
    OriginalFunc chain =
        [&original, &chain_invoked, &chain_value](std::span<const std::int64_t> call_args)
    {
        if (!original)
        {
            return std::int32_t{0};
        }
        chain_invoked = true;
        chain_value = original(call_args);
        return chain_value;
    };
    for (std::size_t i = 0; i + 1U < replacers.size(); ++i)
    {
        Vm* prev_vm = replacers[i];
        OriginalFunc next_orig = std::move(chain);
        chain = [prev_vm, api_copy = std::string(api), next = std::move(next_orig), &chain_invoked,
                 &chain_value](std::span<const std::int64_t> call_args)
        {
            if (const auto res = prev_vm->CallFuncReplace(api_copy, call_args, next);
                res && res->handled)
            {
                chain_invoked = true;
                chain_value = res->value;
                return res->value;
            }
            return next ? next(call_args) : std::int32_t{0};
        };
    }
    Vm* outer = replacers.back();
    if (auto rep = outer->CallFuncReplace(api, args, chain); rep && rep->handled)
    {
        return *rep;
    }
    if (chain_invoked)
    {
        return FuncCallResult{.handled = true, .value = chain_value};
    }
    const std::int32_t fallback = chain ? chain(args) : std::int32_t{0};
    return chain_invoked ? FuncCallResult{.handled = true, .value = fallback} : FuncCallResult{};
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

bool ModScriptRuntime::HasFuncById(int hook_id, std::string_view api) const
{
    (void)api;
    if (!m_snapshot || hook_id < 0 || static_cast<std::size_t>(hook_id) >= m_snapshot->by_id.size())
    {
        return false;
    }
    const HookDispatchSlot& slot = m_snapshot->by_id[static_cast<std::size_t>(hook_id)];
    const auto active = [](const std::vector<Vm*>& vms)
    { return std::ranges::any_of(vms, [](const Vm* vm) { return !vm->Disabled(); }); };
    return active(slot.func_pre) || active(slot.func_replace) || active(slot.func_post);
}

bool ModScriptRuntime::HasFunc(std::string_view api) const
{
    if (!m_snapshot)
    {
        return false;
    }
    const auto it = m_snapshot->api_to_id.find(api);
    if (it == m_snapshot->api_to_id.end())
    {
        return false;
    }
    return HasFuncById(it->second, api);
}

FuncCallResult ModScriptRuntime::FuncCallById(int hook_id, std::string_view api,
                                              std::span<const std::int64_t> args,
                                              const OriginalFunc& original)
{
    const auto snap = ActiveSnapshot();
    if (!snap || hook_id < 0 || static_cast<std::size_t>(hook_id) >= snap->by_id.size())
    {
        return original ? FuncCallResult{.handled = true, .value = original(args)}
                        : FuncCallResult{};
    }
    const auto idx = static_cast<std::size_t>(hook_id);
    if (m_in_func.size() <= idx)
    {
        m_in_func.resize(idx + 1U, 0U);
    }
    if (m_in_func[idx] != 0U)
    {
        return {};
    }
    m_in_func[idx] = 1U;
    const HookDispatchSlot& slot = snap->by_id[idx];
    FuncCallResult outcome = RunFuncPre(slot, api, args);
    if (!outcome.handled)
    {
        outcome = RunFuncReplace(slot, api, args, original);
    }
    if (outcome.handled)
    {
        outcome.value = RunFuncPost(slot, api, outcome.value, args);
    }
    m_in_func[idx] = 0U;
    return outcome;
}

FuncCallResult ModScriptRuntime::FuncCall(std::string_view api, std::span<const std::int64_t> args,
                                          const OriginalFunc& original)
{
    const auto snap = ActiveSnapshot();
    if (!snap)
    {
        return original ? FuncCallResult{.handled = true, .value = original(args)}
                        : FuncCallResult{};
    }
    const auto it = snap->api_to_id.find(api);
    if (it == snap->api_to_id.end())
    {
        return original ? FuncCallResult{.handled = true, .value = original(args)}
                        : FuncCallResult{};
    }
    return FuncCallById(it->second, api, args, original);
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
    const auto snap = ActiveSnapshot();
    if (!snap)
    {
        return false;
    }
    const auto it = snap->script_opcodes.find(op);
    if (it == snap->script_opcodes.end() || it->second.empty())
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
    auto next = std::make_shared<DispatchSnapshot>();
    next->by_id.resize(m_registered_ids.size());
    next->api_to_id = m_registered_ids;
    const auto ensure_slot = [this, &next](std::string_view api) -> HookDispatchSlot&
    {
        const int id = LookupOrRegisterId(api);
        const auto idx = static_cast<std::size_t>(id);
        if (next->by_id.size() <= idx)
        {
            next->by_id.resize(idx + 1U);
        }
        next->api_to_id.try_emplace(std::string(api), id);
        return next->by_id[idx];
    };
    const auto add = [&](const std::vector<std::string_view>& apis,
                         std::vector<Vm*> HookDispatchSlot::* slot, Vm* vm)
    {
        for (const std::string_view api : apis)
        {
            (ensure_slot(api).*slot).push_back(vm);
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
            next->script_opcodes[op].push_back(vm);
        }
    }
    if (m_in_func.size() < next->by_id.size())
    {
        m_in_func.resize(next->by_id.size(), 0U);
    }
    m_snapshot = std::move(next);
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
