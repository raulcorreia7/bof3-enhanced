#include "engine/modding/script/vm_internal.h"
#include "mod_library.h"
#include "sdk_modules.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <format>
#include <functional>
#include <lua.h>
#include <luacode.h>
#include <lualib.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace modding
{
namespace
{
constexpr std::array kBaseLibraries{
    luaL_Reg{"", luaopen_base},
    luaL_Reg{LUA_COLIBNAME, luaopen_coroutine},
    luaL_Reg{LUA_TABLIBNAME, luaopen_table},
    luaL_Reg{LUA_STRLIBNAME, luaopen_string},
    luaL_Reg{LUA_MATHLIBNAME, luaopen_math},
    luaL_Reg{LUA_UTF8LIBNAME, luaopen_utf8},
    luaL_Reg{LUA_BITLIBNAME, luaopen_bit32},
    luaL_Reg{LUA_BUFFERLIBNAME, luaopen_buffer},
    luaL_Reg{LUA_VECLIBNAME, luaopen_vector},
};

void CallOpener(lua_State* state, lua_CFunction open, const char* name)
{
    lua_pushcfunction(state, open, nullptr);
    lua_pushstring(state, name);
    lua_call(state, 1, 0);
}

void RemoveUnseededRandom(lua_State* state)
{
    lua_getglobal(state, LUA_MATHLIBNAME);
    for (const char* name : {"random", "randomseed"})
    {
        lua_pushnil(state);
        lua_setfield(state, -2, name);
    }
    lua_pop(state, 1);
    // Strip environment manipulation globals before sandboxing the state.
    for (const char* name : {"getfenv", "setfenv"})
    {
        lua_pushnil(state);
        lua_setglobal(state, name);
    }
}

struct CompiledSdkChunk
{
    std::string name;
    std::string bytecode;
};

struct CompiledSdkCache
{
    std::array<CompiledSdkChunk, kSdkModules.size()> modules;
    CompiledSdkChunk api_library;
};

std::string CompileLuauSource(std::string_view source)
{
    constexpr std::array<const char*, kThirdArgIdx> kMutable{"mod", "mods", nullptr};
    lua_CompileOptions options{};
    options.optimizationLevel = 1;
    options.debugLevel = 1;
    options.mutableGlobals = kMutable.data();
    std::size_t length = 0;
    const std::unique_ptr<char, decltype(&std::free)> bytecode(
        luau_compile(source.data(), source.size(), &options, &length), &std::free);
    if (bytecode == nullptr || length == 0U)
    {
        return {};
    }
    return std::string(bytecode.get(), length);
}

const CompiledSdkCache& GetCompiledSdkCache()
{
    static const CompiledSdkCache s_cache = []()
    {
        CompiledSdkCache cache{};
        for (std::size_t i = 0U; i < kSdkModules.size(); ++i)
        {
            cache.modules[i] = CompiledSdkChunk{
                .name = "=" + std::string(kSdkModules[i].name),
                .bytecode = CompileLuauSource(kSdkModules[i].source),
            };
        }
        cache.api_library = CompiledSdkChunk{
            .name = "=bof3",
            .bytecode = CompileLuauSource(kAPILibrary),
        };
        return cache;
    }();
    return s_cache;
}
} // namespace

VmImpl::VmImpl(const VmConfig& config)
    : m_limits(config.limits), m_actions(config.actions),
      m_rng_state(config.rng_seed == 0U ? 1U : config.rng_seed),
      m_rng_base_seed(config.rng_seed == 0U ? 1U : config.rng_seed),
      m_internals_consent(config.grants.internals_consent)
{
    m_id = config.id;
    m_menu = config.menu;
    m_lookup = config.lookup;
    m_valid_text = config.valid_text;
    for (const std::string_view cap : config.grants.capabilities)
    {
        if (const std::uint32_t bit = CapabilityBitFor(cap); bit != 0U)
        {
            m_cap_mask |= bit;
        }
        else if (!cap.empty())
        {
            m_extra_capabilities.emplace_back(cap);
        }
    }
    for (const std::string_view path : config.grants.internals)
    {
        m_internals.emplace_back(path);
    }
    for (const HookSpec& spec : config.specs)
    {
        m_specs.emplace(std::string(spec.api), SpecCopy{spec.kind, spec.row_size});
    }
    for (const auto& [key, val] : config.settings)
    {
        m_settings.emplace_back(std::string(key), val);
    }
}

VmImpl::~VmImpl()
{
    UnsubscribePrototypeGraph();
    const std::string_view owner = OwnerId();
    for (const auto& [key, _] : m_rule_refs)
    {
        ActiveRules().Remove(key.first, owner, key.second);
    }
    m_rule_refs.clear();
    if (m_remote_remove)
    {
        for (const auto& [name, _] : m_remote_interfaces)
        {
            (void)m_remote_remove(owner, name);
        }
    }
    m_remote_interfaces.clear();
    if (m_command_remove)
    {
        for (const auto& [name, _] : m_local_commands)
        {
            (void)m_command_remove(owner, name);
        }
    }
    m_local_commands.clear();
    if (m_state != nullptr)
    {
        lua_close(m_state);
    }
}

void* VmImpl::Allocate(void* context, void* block, std::size_t previous, std::size_t requested)
{
    auto& self = *static_cast<VmImpl*>(context);
    if (requested == 0)
    {
        std::free(block);
        self.m_heap_used -= previous;
        return nullptr;
    }
    if (requested > previous && requested - previous > self.m_limits.heap_bytes - self.m_heap_used)
    {
        return nullptr;
    }
    void* resized = std::realloc(block, requested);
    if (resized != nullptr)
    {
        self.m_heap_used = self.m_heap_used - previous + requested;
    }
    return resized;
}

void VmImpl::Interrupt(lua_State* state, int gc)
{
    auto& self = Self(state);
    if (gc >= 0 || self.m_limits.interrupts == 0U || self.m_interrupts_left-- > 0)
    {
        return;
    }
    self.m_interrupts_left = 0;
    luaL_error(state, "interrupt budget of %u exceeded", self.m_limits.interrupts);
}

void VmImpl::Stage(std::function<void()> commit)
{
    if (m_staged.size() >= m_limits.max_actions)
    {
        m_overflow = true;
        return;
    }
    m_staged.push_back(std::move(commit));
}

int VmImpl::Invoke(lua_State* state)
{
    auto& call = *static_cast<Call*>(lua_touserdata(state, 1));
    if (call.global != nullptr)
    {
        lua_getglobal(state, call.global);
    }
    else
    {
        lua_getref(state, call.ref);
    }
    if (call.original != nullptr)
    {
        lua_getref(state, Self(state).m_original_ref);
    }
    if (call.value)
    {
        lua_pushnumber(state, static_cast<double>(*call.value));
    }
    for (const auto arg : call.args)
    {
        lua_pushnumber(state, static_cast<double>(arg));
    }
    lua_call(state, lua_gettop(state) - 2, 1);
    call.type = lua_type(state, -1);
    call.result = CheckExactInt(state, -1, INT64_MIN, INT64_MAX);
    call.flag = lua_toboolean(state, -1) != 0;
    return 0;
}

std::expected<void, std::string> VmImpl::Protected(lua_CFunction function, void* context)
{
    const int base = lua_gettop(m_thread);
    const int status = lua_cpcall(m_thread, function, context);
    if (status == LUA_OK)
    {
        return {};
    }
    std::string message = "error object is not a string";
    if (status == LUA_ERRMEM)
    {
        m_mem_failed = true;
        m_failures = std::max(m_failures,
                              m_limits.max_failures > 0 ? m_limits.max_failures : Vm::kMaxFailures);
        message = std::format("memory limit of {} bytes exceeded", m_limits.heap_bytes);
    }
    else if (lua_type(m_thread, -1) == LUA_TSTRING)
    {
        message = lua_tostring(m_thread, -1);
    }
    lua_settop(m_thread, base);
    return std::unexpected(std::move(message));
}

void VmImpl::ReportError(std::string_view message)
{
    if (m_limits.max_failures > 0)
    {
        m_failures = std::min(m_limits.max_failures, m_failures + 1);
    }
    else
    {
        ++m_failures;
    }
    if (m_actions && !m_id.empty())
    {
        const bool disabled = IsDisabled();
        const LogSeverity severity = disabled ? LogSeverity::Error : LogSeverity::Warn;
        m_actions->Log(severity,
                       std::format("pack={} failures={} status={} error={}", m_id, m_failures,
                                   disabled ? "disabled" : "rejected", message));
    }
}

void VmImpl::RegisterHostTables(lua_State* state) const
{
    RegisterCoreHostTables(state);
    RegisterPlatformHostTables(state);
    RegisterRenderAndEffectsTables(state);
    RegisterLiveScriptingGlobals(state);
    if (HasCapability(kInternalsCapability))
    {
        constexpr std::array kInternals{luaL_Reg{"has", LuaInternalsHas},
                                        luaL_Reg{nullptr, nullptr}};
        RegisterGlobalTable(state, "internals", kInternals.data());
    }
}

int VmImpl::Open(lua_State* state)
{
    auto& self = *static_cast<VmImpl*>(lua_touserdata(state, 1));
    for (const auto& library : kBaseLibraries)
    {
        CallOpener(state, library.func, library.name);
    }
    RemoveUnseededRandom(state);
    self.RegisterHostTables(state);
    luaL_sandbox(state);

    self.m_thread = lua_newthread(state);
    lua_ref(state, -1);
    lua_pop(state, 1);
    return 0;
}

int VmImpl::OpenThread(lua_State* state)
{
    luaL_sandboxthread(state);
    Self(state).RegisterModsOnThread(state);
    return 0;
}

int VmImpl::RunChunk(lua_State* state)
{
    const auto& chunk = *static_cast<Chunk*>(lua_touserdata(state, 1));
    if (luau_load(state, chunk.name, chunk.code, chunk.length, 0) != LUA_OK)
    {
        lua_error(state);
    }
    lua_call(state, 0, 0);
    return 0;
}

std::expected<void, std::string> VmImpl::RunCompiled(std::string_view chunk_name,
                                                     std::string_view bytecode, bool module)
{
    if (bytecode.empty())
    {
        return std::unexpected("out of memory compiling " + std::string(chunk_name));
    }
    const std::string name(chunk_name);
    Chunk program{name.c_str(), bytecode.data(), bytecode.size()};
    return Transaction(module ? LoadModule : RunChunk, &program, nullptr,
                       [] { return std::expected<void, std::string>{}; });
}

std::expected<void, std::string> VmImpl::CompileAndRun(std::string_view chunk,
                                                       std::string_view source, bool module)
{
    const std::string bytecode = CompileLuauSource(source);
    if (bytecode.empty())
    {
        return std::unexpected("out of memory compiling " + std::string(chunk));
    }
    return RunCompiled("=" + std::string(chunk), bytecode, module);
}

std::expected<void, std::string> VmImpl::Dispatch(Call& call, std::string_view api,
                                                  std::int64_t low, std::int64_t high, bool pre,
                                                  bool post)
{
    if (call.args.size() > kMaxArgs)
    {
        return std::unexpected("too many arguments");
    }
    return Transaction(Invoke, &call, call.original,
                       [&]() -> std::expected<void, std::string>
                       {
                           if (call.result && *call.result >= low && *call.result <= high)
                           {
                               return {};
                           }
                           if ((!call.value || post) &&
                               (call.type == LUA_TNIL || (pre && call.type == LUA_TBOOLEAN)))
                           {
                               return {};
                           }
                           return std::unexpected(std::format(
                               "{} must return an integer in [{}, {}]", api, low, high));
                       });
}

int VmImpl::Integer(lua_State* state, int index, int low, int high)
{
    const auto value = CheckExactInt(state, index, low, high);
    if (!value)
    {
        luaL_error(state, "argument %d must be an integer in [%d, %d]", index, low, high);
    }
    return static_cast<int>(*value);
}

const char* VmImpl::Text(lua_State* state, int index)
{
    std::size_t size = 0;
    const char* text = luaL_checklstring(state, index, &size);
    const std::size_t limit = Self(state).m_limits.max_text_bytes;
    if (size > limit || std::string_view(text, size).contains('\0'))
    {
        luaL_error(state, "invalid text length or embedded NUL");
    }
    return text;
}

void VmImpl::Read(void* dst, const void* source, std::size_t size) const
{
    std::memcpy(dst, source, size);
    const auto begin = reinterpret_cast<std::uintptr_t>(source);
    for (const auto& write : m_pending.writes)
    {
        const auto start = reinterpret_cast<std::uintptr_t>(write.address);
        const auto first = std::max(begin, start);
        const auto last = std::min(begin + size, start + write.bytes.size());
        if (first < last)
        {
            std::memcpy(static_cast<char*>(dst) + (first - begin),
                        write.bytes.data() + (first - start), last - first);
        }
    }
}

void VmImpl::Queue(lua_State* state, void* address, const void* bytes, std::size_t size)
{
    if (m_pending.writes.size() >= m_limits.max_writes)
    {
        luaL_error(state, "write budget exceeded");
    }
    m_pending.writes.push_back({address, std::string(static_cast<const char*>(bytes), size)});
}

void VmImpl::Commit(const Pending& pending) const
{
    for (const auto& [key, value] : pending.settings)
    {
        m_menu.set(key, value);
    }
    for (const auto& entry : pending.writes)
    {
        std::memcpy(entry.address, entry.bytes.data(), entry.bytes.size());
    }
    for (const auto& [key, count] : pending.counts)
    {
        m_records->inventory(key.first, key.second, count);
    }
}

ModRecord& VmImpl::View(lua_State* state)
{
    auto& self = Self(state);
    const char* name = Text(state, 1);
    const int id = Integer(state, 2, 0);
    self.m_view = {};
    if (!self.m_records || !self.m_records->view(name, id, &self.m_view) ||
        self.m_view.count > MOD_MAX_FIELDS || self.m_view.size > self.m_limits.max_transfer)
    {
        luaL_error(state, "unknown or unavailable record %s[%d]", name, id);
    }
    return self.m_view;
}

double VmImpl::DecodeFieldNumber(const ModField& field, std::uint32_t value) noexcept
{
    if (field.minimum >= 0)
    {
        return static_cast<double>(value);
    }
    if (field.width == 1U)
    {
        return static_cast<double>(static_cast<std::int8_t>(value));
    }
    if (field.width == 2U)
    {
        return static_cast<double>(static_cast<std::int16_t>(value));
    }
    return static_cast<double>(static_cast<std::int32_t>(value));
}

int VmImpl::LoadModule(lua_State* state)
{
    const auto& chunk = *static_cast<Chunk*>(lua_touserdata(state, 1));
    lua_getglobal(state, "_modules");
    if (luau_load(state, chunk.name, chunk.code, chunk.length, 0) != LUA_OK)
    {
        lua_error(state);
    }
    lua_setfield(state, -2, chunk.name + 1);
    return 0;
}

std::expected<void, std::string>
VmImpl::LoadHelperModules(const std::map<std::string, std::string>* scripts)
{
    if (scripts == nullptr)
    {
        return {};
    }
    constexpr std::string_view kSuffix = ".luau";
    for (const auto& [file, source] : *scripts)
    {
        if (file == "control.luau" || file == "mod.luau" || file == "settings.luau" ||
            file == "data.luau" || file == "data-updates.luau" || file == "data-final-fixes.luau" ||
            !file.ends_with(kSuffix))
        {
            continue;
        }
        if (auto loaded = CompileAndRun(file.substr(0, file.size() - kSuffix.size()), source, true);
            !loaded)
        {
            return loaded;
        }
    }
    return {};
}

std::expected<void, std::string> VmImpl::Extensions(const VmConfig& config)
{
    m_records = config.records;
    m_extended = config.extended;
    if (auto setup = Protected(RegisterExtensions, nullptr); !setup)
    {
        return setup;
    }
    const CompiledSdkCache& sdk_cache = GetCompiledSdkCache();
    for (const CompiledSdkChunk& compiled : sdk_cache.modules)
    {
        if (auto loaded = RunCompiled(compiled.name, compiled.bytecode, true); !loaded)
        {
            return loaded;
        }
    }
    if (auto helpers = LoadHelperModules(config.scripts); !helpers)
    {
        return helpers;
    }
    m_in_load = true;
    auto result = RunCompiled(sdk_cache.api_library.name, sdk_cache.api_library.bytecode);
    m_in_load = false;
    return result;
}

Vm::Vm(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}

Vm::~Vm() = default;

std::expected<std::unique_ptr<Vm>, std::string> Vm::Create(const VmConfig& config)
{
    auto impl = std::make_unique<Impl>(config);
    impl->m_extended = config.extended;
    impl->m_state = lua_newstate(Impl::Allocate, impl.get());
    if (impl->m_state == nullptr)
    {
        return std::unexpected(
            std::format("memory limit of {} bytes exceeded", config.limits.heap_bytes));
    }
    lua_callbacks(impl->m_state)->userdata = impl.get();
    lua_callbacks(impl->m_state)->interrupt = Impl::Interrupt;
    impl->m_interrupts_left = config.limits.interrupts;
    const int status = lua_cpcall(impl->m_state, Impl::Open, impl.get());
    if (status != LUA_OK || lua_cpcall(impl->m_thread, Impl::OpenThread, impl.get()) != LUA_OK)
    {
        return std::unexpected(
            std::format("memory limit of {} bytes exceeded", config.limits.heap_bytes));
    }
    if (config.scripts || config.records || config.menu.rows)
    {
        if (auto ready = impl->Extensions(config); !ready)
        {
            return std::unexpected(std::move(ready.error()));
        }
    }
    auto vm = std::unique_ptr<Vm>(new Vm(std::move(impl)));
    if (!config.storage.empty() && !vm->RestoreStorage(config.storage))
    {
        return std::unexpected("could not restore script storage");
    }
    return vm;
}

std::expected<void, std::string> Vm::Load(std::string_view chunk, std::string_view source)
{
    m_impl->m_stage = "control";
    m_impl->m_in_data_stage = false;
    m_impl->m_in_load = true;
    m_impl->SyncDataStageGlobal();
    auto result = m_impl->CompileAndRun(chunk, source);
    m_impl->m_in_load = false;
    return result;
}

void Vm::SetDataStage(DataStageState* state, std::string_view stage)
{
    m_impl->m_data_stage = state;
    m_impl->m_stage = std::string(stage);
    m_impl->ResubscribePrototypeGraph();
    m_impl->SyncDataStageGlobal();
}

std::expected<void, std::string> Vm::RunStageChunk(std::string_view chunk, std::string_view source,
                                                   std::string_view stage)
{
    const bool is_data = (stage != "control");
    const std::string prev_stage = std::exchange(m_impl->m_stage, std::string(stage));
    const bool prev_data = std::exchange(m_impl->m_in_data_stage, is_data);
    const bool prev_load = std::exchange(m_impl->m_in_load, !is_data);
    m_impl->SyncDataStageGlobal();
    std::optional<PrototypeGraph::Snapshot> snapshot;
    const bool prev_frozen = m_impl->ActiveDataStage().frozen;
    if (is_data)
    {
        snapshot = m_impl->ActiveDataStage().graph.TakeSnapshot();
    }
    auto result = m_impl->CompileAndRun(chunk, source);
    m_impl->m_stage = prev_stage;
    m_impl->m_in_data_stage = prev_data;
    m_impl->m_in_load = prev_load;
    m_impl->SyncDataStageGlobal();
    if (!result && snapshot)
    {
        m_impl->ActiveDataStage().graph.RestoreSnapshot(std::move(*snapshot));
        m_impl->ActiveDataStage().frozen = prev_frozen;
    }
    return result;
}

void Vm::ClearDataOverrides()
{
    m_impl->m_data_overrides.clear();
}

void Vm::CopyDataOverridesFrom(const Vm& other)
{
    m_impl->m_data_overrides = other.m_impl->m_data_overrides;
}

const DataStageState& Vm::DataStage() const
{
    return m_impl->ActiveDataStage();
}

PrototypeGraph& Vm::Prototypes()
{
    return m_impl->ActiveDataStage().graph;
}

const PrototypeGraph& Vm::Prototypes() const
{
    return m_impl->ActiveDataStage().graph;
}

void Vm::SetRuleRegistry(RulePipelineRegistry* rules)
{
    if (m_impl->m_rules != rules)
    {
        const std::string_view owner = m_impl->OwnerId();
        for (const auto& [key, _] : m_impl->m_rule_refs)
        {
            m_impl->ActiveRules().Remove(key.first, owner, key.second);
        }
        m_impl->m_rules = rules;
    }
}

void Vm::SetOwnerId(std::string_view owner_id)
{
    m_impl->m_owner_id = std::string(owner_id);
}

RulePipelineRegistry& Vm::Rules()
{
    return m_impl->ActiveRules();
}

const RulePipelineRegistry& Vm::Rules() const
{
    return m_impl->ActiveRules();
}

std::expected<void, std::string> Vm::LoadPack(const std::string& id, std::string_view data,
                                              std::string_view control,
                                              std::string_view data_updates,
                                              std::string_view data_final_fixes)
{
    struct DataPass
    {
        std::string_view file;
        std::string_view src;
        std::string_view stage;
    };

    const bool own_stage = (m_impl->m_data_stage == nullptr);
    const auto snapshot = m_impl->ActiveDataStage().graph.TakeSnapshot();
    const bool prev_frozen = m_impl->ActiveDataStage().frozen;
    m_impl->m_defer = !control.empty();
    const std::array<DataPass, 3> passes{
        {{"/data.luau", data, "data"},
         {"/data-updates.luau", data_updates, "data-updates"},
         {"/data-final-fixes.luau", data_final_fixes, "data-final-fixes"}}};
    for (const auto& pass : passes)
    {
        if (pass.src.empty())
        {
            continue;
        }
        if (auto loaded = RunStageChunk(id + std::string(pass.file), pass.src, pass.stage); !loaded)
        {
            m_impl->m_defer = false;
            m_impl->m_load_actions.clear();
            m_impl->m_load_writes = {};
            m_impl->ActiveDataStage().graph.RestoreSnapshot(snapshot);
            m_impl->ActiveDataStage().frozen = prev_frozen;
            ClearDataOverrides();
            return loaded;
        }
    }
    m_impl->m_defer = false;
    if (own_stage)
    {
        m_impl->ActiveDataStage().graph.CaptureBaseSnapshot();
        m_impl->ActiveDataStage().frozen = true;
    }
    return control.empty() ? std::expected<void, std::string>{}
                           : RunStageChunk(id + "/control.luau", control, "control");
}

std::expected<void, std::string> Vm::LoadData(std::string_view chunk, std::string_view source)
{
    return RunStageChunk(chunk, source, "data");
}

std::expected<std::int64_t, std::string> Vm::Filter(std::string_view api, std::int64_t value,
                                                    std::span<const std::int64_t> args,
                                                    std::int64_t min, std::int64_t max)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_filters.find(api);
    if (it == m_impl->m_filters.end())
    {
        return value;
    }
    const std::vector<int> refs = it->second;
    std::int64_t current = value;
    for (const int ref : refs)
    {
        Impl::Call call{.ref = ref, .args = args, .value = current};
        if (auto run = m_impl->Dispatch(call, api, min, max); !run)
        {
            return std::unexpected(std::move(run.error()));
        }
        current = call.result.value_or(current);
    }
    return current;
}

std::expected<std::int64_t, std::string> Vm::Filter(std::string_view function, std::int64_t value,
                                                    std::int64_t min, std::int64_t max)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    if (m_impl->m_filters.contains(function))
    {
        return Filter(function, value, {}, min, max);
    }
    const std::string name(function);
    Impl::Call call{.global = name.c_str(), .args = {}, .value = value};
    if (auto run = m_impl->Dispatch(call, function, min, max); !run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return call.result.value_or(value);
}

std::expected<bool, std::string> Vm::Notify(std::string_view api,
                                            std::span<const std::int64_t> args, bool allow_cancel)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    if (api == "settings.change" && m_impl->m_menu.rows && args.size() == 1)
    {
        auto index = static_cast<std::size_t>(args.front());
        if (auto synced = m_impl->Protected(Impl::SyncSetting, &index); !synced)
        {
            return std::unexpected(std::move(synced.error()));
        }
    }
    if (args.size() > Impl::kMaxArgs)
    {
        return std::unexpected("too many arguments");
    }
    const auto it = m_impl->m_events.find(api);
    if (it == m_impl->m_events.end())
    {
        return false;
    }
    const std::vector<int> refs = it->second;
    bool cancelled = false;
    for (const int ref : refs)
    {
        Impl::Call call{.ref = ref, .args = args};
        if (auto run = m_impl->Transaction(Impl::Invoke, &call, nullptr,
                                           [] { return std::expected<void, std::string>{}; });
            !run)
        {
            return std::unexpected(std::move(run.error()));
        }
        const bool ret_false = call.type == LUA_TBOOLEAN && !call.flag;
        cancelled |= ret_false;
    }
    return allow_cancel && cancelled;
}

std::expected<FuncCallResult, std::string> Vm::CallFuncPre(std::string_view api,
                                                           std::span<const std::int64_t> args)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.pre == LUA_NOREF)
    {
        return FuncCallResult{};
    }
    Impl::Call call{.ref = it->second.pre, .args = args};
    if (auto run = m_impl->Dispatch(call, api, INT32_MIN, INT32_MAX, true); !run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return FuncCallResult{.handled = call.result.has_value() || call.flag,
                          .value =
                              static_cast<std::int32_t>(call.result.value_or(call.flag ? 1 : 0))};
}

std::expected<FuncCallResult, std::string> Vm::CallFuncReplace(std::string_view api,
                                                               std::span<const std::int64_t> args,
                                                               const OriginalFunc& original)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.replace == LUA_NOREF)
    {
        return FuncCallResult{};
    }
    Impl::Call call{.ref = it->second.replace, .args = args, .original = &original};
    if (auto run = m_impl->Dispatch(call, api); !run)
    {
        return std::unexpected(std::move(run.error()));
    }
    if (call.type == LUA_TNIL)
    {
        return FuncCallResult{.handled = false, .value = 0};
    }
    return FuncCallResult{.handled = true,
                          .value = static_cast<std::int32_t>(call.result.value_or(0))};
}

std::expected<std::int32_t, std::string> Vm::CallFuncPost(std::string_view api, std::int32_t result,
                                                          std::span<const std::int64_t> args)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_funcs.find(api);
    if (it == m_impl->m_funcs.end() || it->second.post == LUA_NOREF)
    {
        return result;
    }
    Impl::Call call{.ref = it->second.post, .args = args, .value = result};
    if (auto run = m_impl->Dispatch(call, api, INT32_MIN, INT32_MAX, false, true); !run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return static_cast<std::int32_t>(call.result.value_or(result));
}

bool Vm::HasFilter(std::string_view api) const
{
    return m_impl->m_filters.contains(api);
}

bool Vm::HasEvent(std::string_view api) const
{
    return m_impl->m_events.contains(api);
}

bool Vm::HasFuncPre(std::string_view api) const
{
    const auto it = m_impl->m_funcs.find(api);
    return it != m_impl->m_funcs.end() && it->second.pre != LUA_NOREF;
}

bool Vm::HasFuncReplace(std::string_view api) const
{
    const auto it = m_impl->m_funcs.find(api);
    return it != m_impl->m_funcs.end() && it->second.replace != LUA_NOREF;
}

bool Vm::HasFuncPost(std::string_view api) const
{
    const auto it = m_impl->m_funcs.find(api);
    return it != m_impl->m_funcs.end() && it->second.post != LUA_NOREF;
}

namespace
{
template <typename Map> void CollectNonEmptyKeys(const Map& map, std::vector<std::string_view>& out)
{
    out.reserve(map.size());
    for (const auto& [api, refs] : map)
    {
        if (!refs.empty())
        {
            out.emplace_back(api);
        }
    }
}
} // namespace

RegisteredHookSummary Vm::RegisteredHooks() const
{
    RegisteredHookSummary summary;
    CollectNonEmptyKeys(m_impl->m_filters, summary.filters);
    CollectNonEmptyKeys(m_impl->m_events, summary.events);
    for (const auto& [api, entry] : m_impl->m_funcs)
    {
        if (entry.pre != LUA_NOREF)
        {
            summary.func_pre.emplace_back(api);
        }
        if (entry.replace != LUA_NOREF)
        {
            summary.func_replace.emplace_back(api);
        }
        if (entry.post != LUA_NOREF)
        {
            summary.func_post.emplace_back(api);
        }
    }
    for (const auto& [op, refs] : m_impl->m_script_opcodes)
    {
        if (!refs.empty())
        {
            summary.script_opcodes.push_back(op);
        }
    }
    std::ranges::sort(summary.filters);
    std::ranges::sort(summary.events);
    std::ranges::sort(summary.func_pre);
    std::ranges::sort(summary.func_replace);
    std::ranges::sort(summary.func_post);
    std::ranges::sort(summary.script_opcodes);
    return summary;
}

std::optional<bool> Vm::Toggle(std::string_view api) const
{
    const auto it = m_impl->m_toggles.find(api);
    return it == m_impl->m_toggles.end() ? std::nullopt : std::optional<bool>(it->second);
}

std::optional<std::int64_t> Vm::Cap(std::string_view name) const
{
    const auto it = m_impl->m_caps.find(name);
    return it == m_impl->m_caps.end() ? std::nullopt : std::optional<std::int64_t>(it->second);
}

std::expected<bool, std::string> Vm::CallScriptOpcode(int op, std::uint32_t ctx_addr)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected(
            std::format("disabled after {} failures", m_impl->m_limits.max_failures));
    }
    const auto it = m_impl->m_script_opcodes.find(op);
    if (it == m_impl->m_script_opcodes.end() || it->second.empty())
    {
        return false;
    }
    const std::array<std::int64_t, 2> args{op, static_cast<std::int64_t>(ctx_addr)};
    const std::vector<int> refs = it->second;
    for (const int ref : refs)
    {
        Impl::Call call{.ref = ref, .args = args};
        if (auto run = m_impl->Transaction(Impl::Invoke, &call, nullptr,
                                           [] { return std::expected<void, std::string>{}; });
            !run)
        {
            return std::unexpected(std::move(run.error()));
        }
        const bool handled =
            (call.type == LUA_TBOOLEAN && call.flag) || (call.result && *call.result != 0);
        if (handled)
        {
            return true;
        }
    }
    return false;
}

std::span<const RowOverride> Vm::DataOverrides(std::string_view table_api) const
{
    const auto it = m_impl->m_data_overrides.find(table_api);
    if (it == m_impl->m_data_overrides.end())
    {
        return {};
    }
    return it->second;
}

std::uint64_t Vm::RngState() const
{
    return m_impl->m_rng_state;
}

void Vm::SetRngState(std::uint64_t state)
{
    m_impl->m_rng_state = state;
}

std::string Vm::SerializeStorage() const
{
    return SerializeStorageTable(m_impl->m_thread, m_impl->m_storage_ref,
                                 m_impl->m_limits.max_storage_entries,
                                 m_impl->m_limits.max_storage_bytes);
}

bool Vm::RestoreStorage(std::string_view encoded)
{
    std::vector<StorageLine> entries;
    if (!ParseStorageBlob(encoded, entries, m_impl->m_limits.max_storage_entries,
                          m_impl->m_limits.max_storage_bytes))
    {
        return false;
    }
    const auto restore = [](lua_State* state)
    {
        const auto& rows = *static_cast<std::vector<StorageLine>*>(lua_touserdata(state, 1));
        lua_getref(state, Impl::Self(state).m_storage_ref);
        lua_cleartable(state, -1);
        for (const auto& [key, value] : rows)
        {
            lua_pushlstring(state, key.data(), key.size());
            PushStorageValue(state, value);
            lua_rawset(state, -kThirdArgIdx);
        }
        return 0;
    };
    return m_impl->Protected(restore, &entries).has_value();
}

namespace
{
struct ReplEvalCtx
{
    const char* code = nullptr;
    std::size_t len = 0;
    std::string output;
};

struct ReplLoadProbe
{
    const char* code = nullptr;
    std::size_t len = 0;
};

int RunReplEvalChunk(lua_State* state)
{
    auto& ctx = *static_cast<ReplEvalCtx*>(lua_touserdata(state, 1));
    const int base = lua_gettop(state);
    if (luau_load(state, "=repl", ctx.code, ctx.len, 0) != LUA_OK)
    {
        lua_error(state);
    }
    lua_call(state, 0, LUA_MULTRET);
    const int nret = lua_gettop(state) - base;
    for (int i = 1; i <= nret; ++i)
    {
        if (i > 1)
        {
            ctx.output += '\t';
        }
        ctx.output += FormatLuaValue(state, base + i);
    }
    lua_settop(state, base);
    return 0;
}

int ProbeReplLoad(lua_State* state)
{
    const auto& probe = *static_cast<const ReplLoadProbe*>(lua_touserdata(state, 1));
    const int rc = luau_load(state, "=repl", probe.code, probe.len, 0);
    if (rc == LUA_OK)
    {
        lua_pop(state, 1);
        return 0;
    }
    lua_error(state);
}

void PushStructuredEventTable(lua_State* state, const StructuredEvent& event)
{
    constexpr int kEventFieldCount = 15;
    lua_createtable(state, 0, kEventFieldCount);
    lua_pushlstring(state, event.kind.data(), event.kind.size());
    lua_setfield(state, -2, "kind");
    lua_pushinteger(state, static_cast<int>(event.cue));
    lua_setfield(state, -2, "cue");
    lua_pushinteger(state, static_cast<int>(event.category));
    lua_setfield(state, -2, "category");
    lua_pushinteger(state, static_cast<int>(event.style));
    lua_setfield(state, -2, "style");
    lua_pushnumber(state, static_cast<double>(event.intensity));
    lua_setfield(state, -2, "intensity");
    lua_pushinteger(state, static_cast<int>(event.spell_id));
    lua_setfield(state, -2, "spell_id");
    lua_pushinteger(state, static_cast<int>(event.element_mask));
    lua_setfield(state, -2, "element_mask");
    lua_pushinteger(state, static_cast<int>(event.ability_category));
    lua_setfield(state, -2, "ability_category");
    lua_pushinteger(state, static_cast<int>(event.power));
    lua_setfield(state, -2, "power");
    lua_pushinteger(state, static_cast<int>(event.combo_step));
    lua_setfield(state, -2, "combo_step");
    lua_pushinteger(state, static_cast<int>(event.actor_slot));
    lua_setfield(state, -2, "actor_slot");
    lua_pushinteger(state, static_cast<int>(event.surface_type));
    lua_setfield(state, -2, "surface_type");
    lua_pushboolean(state, event.aoe ? 1 : 0);
    lua_setfield(state, -2, "aoe");
    lua_pushboolean(state, event.boss_flag ? 1 : 0);
    lua_setfield(state, -2, "boss_flag");
    lua_pushnumber(state, static_cast<double>(event.damage_ratio));
    lua_setfield(state, -2, "damage_ratio");
}
} // namespace

std::expected<std::string, std::string> Vm::Eval(std::string_view code)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected("vm disabled");
    }
    constexpr std::array<const char*, kThirdArgIdx> kMutable{"mod", "mods", nullptr};
    lua_CompileOptions options{};
    options.optimizationLevel = 1;
    options.debugLevel = 1;
    options.mutableGlobals = kMutable.data();
    const std::string expr_src = "return " + std::string(code);
    std::size_t length = 0;
    const std::unique_ptr<char, decltype(&std::free)> expr_bc(
        luau_compile(expr_src.data(), expr_src.size(), &options, &length), &std::free);
    ReplLoadProbe probe{expr_bc.get(), length};
    const bool is_expr = expr_bc != nullptr && m_impl->Protected(ProbeReplLoad, &probe).has_value();
    const std::string_view chosen = is_expr ? std::string_view(expr_src) : code;
    std::size_t len = 0;
    const std::unique_ptr<char, decltype(&std::free)> bc(
        luau_compile(chosen.data(), chosen.size(), &options, &len), &std::free);
    if (bc == nullptr)
    {
        return std::unexpected("compile OOM");
    }
    ReplEvalCtx ctx{bc.get(), len, {}};
    const auto res = m_impl->Transaction(RunReplEvalChunk, &ctx, nullptr,
                                         [] { return std::expected<void, std::string>{}; });
    if (!res)
    {
        return std::unexpected(res.error());
    }
    return ctx.output;
}

std::expected<bool, std::string> Vm::InvokeCallback(int callback_id,
                                                    std::span<const std::int64_t> args)
{
    const auto it = m_impl->m_callbacks.find(callback_id);
    if (it == m_impl->m_callbacks.end())
    {
        return std::unexpected("unknown callback");
    }
    Impl::Call call{.ref = it->second, .args = args};
    auto run = m_impl->Transaction(Impl::Invoke, &call, nullptr,
                                   [] { return std::expected<void, std::string>{}; });
    if (!run)
    {
        return std::unexpected(std::move(run.error()));
    }
    return call.type == LUA_TNIL ? true : call.flag;
}

std::expected<std::string, std::string> Vm::InvokeConsoleCommand(int callback_id,
                                                                 std::string_view arg_line)
{
    const auto it = m_impl->m_callbacks.find(callback_id);
    if (it == m_impl->m_callbacks.end())
    {
        return std::unexpected("unknown console command callback");
    }

    struct CmdCtx
    {
        int ref;
        std::string_view arg;
        std::string result;
    } ctx{it->second, arg_line, {}};

    const auto run = m_impl->Transaction(
        [](lua_State* state)
        {
            auto& c = *static_cast<CmdCtx*>(lua_touserdata(state, 1));
            lua_getref(state, c.ref);
            lua_pushlstring(state, c.arg.data(), c.arg.size());
            lua_call(state, 1, 1);
            if (!lua_isnil(state, -1))
            {
                c.result = FormatLuaValue(state, -1);
            }
            return 0;
        },
        &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
    if (!run)
    {
        return std::unexpected(run.error());
    }
    return ctx.result;
}

std::expected<std::string, std::string> Vm::CallExport(std::string_view name,
                                                       std::string_view encoded_args)
{
    const auto it = m_impl->m_exports.find(name);
    if (it == m_impl->m_exports.end())
    {
        return std::unexpected(std::format("mod export '{}' not found", name));
    }

    struct RpcCtx
    {
        int ref;
        std::string_view args;
        std::size_t max_bytes;
        std::string result;
    } ctx{it->second, encoded_args, m_impl->m_limits.max_custom_payload_bytes, {}};

    const auto run = m_impl->Transaction(
        [](lua_State* state)
        {
            auto& c = *static_cast<RpcCtx*>(lua_touserdata(state, 1));
            lua_getref(state, c.ref);
            int argc = 0;
            if (!c.args.empty())
            {
                if (!DecodeValue(state, c.args))
                {
                    luaL_error(state, "export arguments could not be decoded");
                }
                if (lua_type(state, -1) == LUA_TTABLE)
                {
                    const int tbl = lua_gettop(state);
                    const int n = lua_objlen(state, tbl);
                    for (int i = 1; i <= n; ++i)
                    {
                        lua_rawgeti(state, tbl, i);
                    }
                    lua_remove(state, tbl);
                    argc = n;
                }
                else
                {
                    lua_pop(state, 1);
                }
            }
            lua_call(state, argc, 1);
            if (!EncodeValue(state, -1, c.result, c.max_bytes))
            {
                luaL_error(state, "export return value could not be serialized");
            }
            return 0;
        },
        &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
    if (!run)
    {
        return std::unexpected(run.error());
    }
    return ctx.result;
}

bool Vm::HasExport(std::string_view name) const
{
    return m_impl->m_exports.contains(name);
}

std::vector<std::string> Vm::ListExports() const
{
    std::vector<std::string> names;
    names.reserve(m_impl->m_exports.size());
    for (const auto& [name, ref] : m_impl->m_exports)
    {
        (void)ref;
        names.push_back(name);
    }
    std::ranges::sort(names);
    return names;
}

void Vm::SetHooksChangedCallback(HooksChangedCallback callback)
{
    m_impl->m_hooks_changed = std::move(callback);
}

void Vm::SetRuntimeQueriesCallback(RuntimeQueriesCallback callback)
{
    m_impl->m_runtime_queries = std::move(callback);
}

void Vm::SetExportCallCallback(ExportCallCallback callback)
{
    m_impl->m_export_call = std::move(callback);
}

void Vm::SetExportQueryCallback(ExportQueryCallback callback)
{
    m_impl->m_export_query = std::move(callback);
}

void Vm::SetExportListCallback(ExportListCallback callback)
{
    m_impl->m_export_list = std::move(callback);
}

void Vm::SetRemoteCallbacks(RemoteRegisterCallback reg, RemoteRemoveCallback rem,
                            RemoteCallCallback call, RemoteListCallback list)
{
    m_impl->m_remote_register = std::move(reg);
    m_impl->m_remote_remove = std::move(rem);
    m_impl->m_remote_call = std::move(call);
    m_impl->m_remote_list = std::move(list);
}

void Vm::SetCommandCallbacks(CommandRegisterCallback reg, CommandRemoveCallback rem,
                             CommandCallCallback call, CommandListCallback list)
{
    m_impl->m_command_register = std::move(reg);
    m_impl->m_command_remove = std::move(rem);
    m_impl->m_command_call = std::move(call);
    m_impl->m_command_list = std::move(list);
}

void Vm::SetReloadCallback(ReloadCallback callback)
{
    m_impl->m_reload_callback = std::move(callback);
}

std::expected<std::string, std::string> Vm::InvokeRemoteMethod(std::string_view interface_name,
                                                               std::string_view fn_name,
                                                               std::string_view encoded_args)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected("vm disabled");
    }
    const auto iface_it = m_impl->m_remote_interfaces.find(interface_name);
    if (iface_it == m_impl->m_remote_interfaces.end())
    {
        return std::unexpected(std::format("remote interface '{}' not found", interface_name));
    }
    const auto fn_it = iface_it->second.find(fn_name);
    if (fn_it == iface_it->second.end())
    {
        return std::unexpected(
            std::format("remote method '{}.{}' not found", interface_name, fn_name));
    }

    struct RemoteInvokeCtx
    {
        int ref;
        std::string_view args;
        std::size_t max_bytes;
        std::string encoded_result;
    } ctx{fn_it->second, encoded_args, m_impl->m_limits.max_custom_payload_bytes, {}};

    const auto run = m_impl->Transaction(
        [](lua_State* state)
        {
            auto& c = *static_cast<RemoteInvokeCtx*>(lua_touserdata(state, 1));
            const int base = lua_gettop(state);
            lua_getref(state, c.ref);
            int argc = 0;
            if (!c.args.empty())
            {
                if (!DecodeValue(state, c.args))
                {
                    luaL_error(state, "remote.call arguments could not be decoded");
                }
                if (lua_type(state, -1) == LUA_TTABLE)
                {
                    const int tbl = lua_gettop(state);
                    lua_getfield(state, tbl, "n");
                    const int n = lua_type(state, -1) == LUA_TNUMBER
                                      ? static_cast<int>(lua_tonumber(state, -1))
                                      : lua_objlen(state, tbl);
                    lua_pop(state, 1);
                    for (int i = 1; i <= n; ++i)
                    {
                        lua_rawgeti(state, tbl, i);
                    }
                    lua_remove(state, tbl);
                    argc = n;
                }
                else
                {
                    lua_pop(state, 1);
                }
            }
            lua_call(state, argc, LUA_MULTRET);
            const int nret = lua_gettop(state) - base;
            lua_createtable(state, nret, 1);
            lua_pushinteger(state, nret);
            lua_setfield(state, -2, "n");
            for (int i = 1; i <= nret; ++i)
            {
                lua_pushvalue(state, base + i);
                lua_rawseti(state, -2, i);
            }
            if (!EncodeValue(state, lua_gettop(state), c.encoded_result, c.max_bytes))
            {
                lua_settop(state, base);
                luaL_error(state, "remote.call return values could not be serialized");
            }
            lua_settop(state, base);
            return 0;
        },
        &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
    if (!run)
    {
        return std::unexpected(run.error());
    }
    return ctx.encoded_result;
}

std::expected<std::string, std::string> Vm::InvokeCommand(std::string_view name,
                                                          std::string_view parameter)
{
    if (m_impl->IsDisabled())
    {
        return std::unexpected("vm disabled");
    }
    const auto it = m_impl->m_local_commands.find(name);
    if (it == m_impl->m_local_commands.end())
    {
        return std::unexpected(std::format("command '{}' not found", name));
    }

    struct CommandInvokeCtx
    {
        int ref;
        std::string_view name;
        std::string_view param;
        std::string result;
    } ctx{it->second.ref, name, parameter, {}};

    const auto run = m_impl->Transaction(
        [](lua_State* state)
        {
            auto& c = *static_cast<CommandInvokeCtx*>(lua_touserdata(state, 1));
            lua_getref(state, c.ref);
            lua_createtable(state, 0, 2);
            lua_pushlstring(state, c.name.data(), c.name.size());
            lua_setfield(state, -2, "name");
            lua_pushlstring(state, c.param.data(), c.param.size());
            lua_setfield(state, -2, "parameter");
            lua_call(state, 1, 1);
            if (!lua_isnil(state, -1))
            {
                c.result = FormatLuaValue(state, -1);
            }
            return 0;
        },
        &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
    if (!run)
    {
        return std::unexpected(run.error());
    }
    return ctx.result;
}

std::expected<void, std::string> Vm::InvokeOnInit()
{
    if (m_impl->IsDisabled() || m_impl->m_on_init_ref == LUA_NOREF)
    {
        return {};
    }
    int ref = m_impl->m_on_init_ref;
    return m_impl->Transaction(
        [](lua_State* state)
        {
            const int cb = *static_cast<const int*>(lua_touserdata(state, 1));
            lua_getref(state, cb);
            lua_call(state, 0, 0);
            return 0;
        },
        &ref, nullptr, [] { return std::expected<void, std::string>{}; });
}

std::expected<void, std::string> Vm::InvokeOnLoad()
{
    if (m_impl->IsDisabled() || m_impl->m_on_load_ref == LUA_NOREF)
    {
        return {};
    }
    int ref = m_impl->m_on_load_ref;
    return m_impl->Transaction(
        [](lua_State* state)
        {
            const int cb = *static_cast<const int*>(lua_touserdata(state, 1));
            lua_getref(state, cb);
            lua_call(state, 0, 0);
            return 0;
        },
        &ref, nullptr, [] { return std::expected<void, std::string>{}; });
}

std::expected<void, std::string>
Vm::InvokeOnConfigurationChanged(const ConfigurationChangeEvent& event)
{
    if (m_impl->IsDisabled() || m_impl->m_on_config_changed_ref == LUA_NOREF)
    {
        return {};
    }

    struct ConfigCtx
    {
        int ref;
        const ConfigurationChangeEvent* event;
    } ctx{m_impl->m_on_config_changed_ref, &event};

    return m_impl->Transaction(
        [](lua_State* state)
        {
            const auto& c = *static_cast<const ConfigCtx*>(lua_touserdata(state, 1));
            lua_getref(state, c.ref);
            lua_createtable(state, 0, 2);
            lua_createtable(state, 0, static_cast<int>(c.event->mod_changes.size()));
            for (const auto& [mod_id, diff] : c.event->mod_changes)
            {
                lua_createtable(state, 0, 2);
                if (diff.old_version)
                {
                    lua_pushlstring(state, diff.old_version->data(), diff.old_version->size());
                    lua_setfield(state, -2, "old_version");
                }
                if (diff.new_version)
                {
                    lua_pushlstring(state, diff.new_version->data(), diff.new_version->size());
                    lua_setfield(state, -2, "new_version");
                }
                lua_setfield(state, -2, mod_id.c_str());
            }
            lua_setfield(state, -2, "mod_changes");
            lua_pushboolean(state, c.event->mod_startup_settings_changed ? 1 : 0);
            lua_setfield(state, -2, "mod_startup_settings_changed");
            lua_call(state, 1, 0);
            return 0;
        },
        &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
}

void Vm::Tick(std::uint64_t tick)
{
    if (m_impl->IsDisabled() || m_impl->m_nth_tick_refs.empty() || tick == 0U)
    {
        return;
    }
    const auto snapshot = m_impl->m_nth_tick_refs;
    for (const auto& [interval, ref] : snapshot)
    {
        if (m_impl->IsDisabled() || interval == 0U || (tick % interval) != 0U)
        {
            continue;
        }

        struct TickCtx
        {
            int ref;
            std::uint64_t tick;
            std::uint64_t interval;
        } ctx{ref, tick, interval};

        std::ignore = m_impl->Transaction(
            [](lua_State* state)
            {
                const auto& c = *static_cast<const TickCtx*>(lua_touserdata(state, 1));
                lua_getref(state, c.ref);
                lua_createtable(state, 0, 2);
                lua_pushnumber(state, static_cast<double>(c.tick));
                lua_setfield(state, -2, "tick");
                lua_pushnumber(state, static_cast<double>(c.interval));
                lua_setfield(state, -2, "nth_tick");
                lua_call(state, 1, 0);
                return 0;
            },
            &ctx, nullptr, [] { return std::expected<void, std::string>{}; });
    }
}

bool Vm::HasNthTickListeners() const noexcept
{
    return !m_impl->m_nth_tick_refs.empty();
}

void Vm::ClearLiveRegistrations()
{
    m_impl->ClearLiveRegistrationsImpl();
}

const Vm::Catalog& Vm::Translations() const
{
    return m_impl->m_text;
}

void Vm::SetCustomEventCallback(CustomEventCallback callback)
{
    m_impl->m_custom_callback = std::move(callback);
}

void Vm::DeliverCustom(std::string_view event, std::string_view payload)
{
    m_impl->DeliverCustomImpl(event, payload);
}

void Vm::BeginEventFrame() noexcept
{
    m_impl->m_events_dispatched_this_frame = 0U;
}

std::size_t Vm::StructuredListenerCount() const noexcept
{
    return m_impl->m_structured_listener_count;
}

std::size_t Vm::DispatchStructuredEvent(const StructuredEvent& event)
{
    if (m_impl->IsDisabled() || m_impl->m_structured_listener_count == 0U ||
        m_impl->m_events_dispatched_this_frame >= m_impl->m_limits.max_events_per_frame)
    {
        return 0U;
    }

    struct StructuredCall
    {
        int ref;
        const StructuredEvent* event;
    };

    bool counted_event = false;
    std::size_t invoked = 0U;
    const auto count = m_impl->m_structured_listeners.size();
    for (std::size_t i = 0U; i < count; ++i)
    {
        if (m_impl->m_mem_failed || m_impl->m_depth >= m_impl->m_limits.max_depth)
        {
            break;
        }
        const auto& slot = m_impl->m_structured_listeners[i];
        if (!slot.active || slot.ref == LUA_NOREF || (slot.kind != "*" && slot.kind != event.kind))
        {
            continue;
        }
        if (!counted_event)
        {
            ++m_impl->m_events_dispatched_this_frame;
            counted_event = true;
        }
        ++m_impl->m_depth;
        auto outer_staged = std::exchange(m_impl->m_staged, {});
        auto outer_writes = std::exchange(m_impl->m_pending, {});
        const bool outer_overflow = std::exchange(m_impl->m_overflow, false);
        const auto outer_interrupts =
            std::exchange(m_impl->m_interrupts_left, m_impl->m_limits.interrupts);
        StructuredCall call{slot.ref, &event};
        auto run = m_impl->Protected(
            [](lua_State* state)
            {
                const auto& c = *static_cast<const StructuredCall*>(lua_touserdata(state, 1));
                lua_getref(state, c.ref);
                PushStructuredEventTable(state, *c.event);
                lua_call(state, 1, 0);
                return 0;
            },
            &call);
        m_impl->m_interrupts_left = outer_interrupts;
        if (run && m_impl->m_overflow)
        {
            run = std::unexpected("action budget exceeded");
        }
        auto staged = std::exchange(m_impl->m_staged, std::move(outer_staged));
        auto writes = std::exchange(m_impl->m_pending, std::move(outer_writes));
        m_impl->m_overflow = outer_overflow;
        --m_impl->m_depth;
        if (run)
        {
            m_impl->Commit(writes);
            for (auto& action : staged)
            {
                if (action)
                {
                    action();
                }
            }
            ++invoked;
        }
        else
        {
            const std::string_view message = run.error().empty()
                                                 ? std::string_view("events.on listener error")
                                                 : std::string_view(run.error());
            m_impl->ReportError(message);
            if (m_impl->m_id.empty() && m_impl->m_actions != nullptr)
            {
                m_impl->m_actions->Log(LogSeverity::Error, message);
            }
        }
    }
    return invoked;
}

bool Vm::Disabled() const
{
    return m_impl->IsDisabled();
}

int Vm::Failures() const
{
    return m_impl->m_failures;
}

void Vm::ResetFailures() noexcept
{
    m_impl->m_failures = 0;
    m_impl->m_mem_failed = false;
}

} // namespace modding
