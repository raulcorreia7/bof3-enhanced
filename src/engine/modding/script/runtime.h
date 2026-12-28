#pragma once

#include "engine/modding/script/records.h"
#include "engine/modding/script/vm.h"

#include <ankerl/unordered_dense.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace modding
{

struct ModLoadRequest
{
    std::string id{};
    std::string version{};
    std::string control_source{};
    std::string settings_source{};
    std::string data_source{};
    std::string data_updates_source{};
    std::string data_final_fixes_source{};
    VmConfig config{};
};

struct ModLoadError
{
    std::string id;
    std::string stage;
    std::string message;
};

class IModRuntime
{
public:
    virtual ~IModRuntime() = default;
    virtual std::int64_t Filter(std::string_view api, std::int64_t value,
                                std::span<const std::int64_t> args, std::int64_t min,
                                std::int64_t max) = 0;
    virtual bool Notify(std::string_view api, std::span<const std::int64_t> args,
                        bool allow_cancel) = 0;
    [[nodiscard]] virtual bool HasFunc(std::string_view api) const = 0;
    virtual FuncCallResult FuncCall(std::string_view api, std::span<const std::int64_t> args,
                                    const OriginalFunc& original = {}) = 0;
    [[nodiscard]] virtual int Toggle(std::string_view api) const = 0;
    [[nodiscard]] virtual std::int64_t Cap(std::string_view name,
                                           std::int64_t default_val) const = 0;
    [[nodiscard]] virtual bool ScriptOpcode(int op, std::uint32_t ctx_addr) = 0;
    [[nodiscard]] virtual std::span<const RowOverride> Rows(std::string_view api) const = 0;

    virtual void EmitCustom(std::string_view /*event*/, std::string_view /*payload*/) {}

    [[nodiscard]] virtual int ResolveHookId(std::string_view /*api*/) { return -1; }

    virtual std::int64_t FilterById(int /*hook_id*/, std::string_view api, std::int64_t value,
                                    std::span<const std::int64_t> args, std::int64_t min,
                                    std::int64_t max)
    {
        return Filter(api, value, args, min, max);
    }

    virtual bool NotifyById(int /*hook_id*/, std::string_view api,
                            std::span<const std::int64_t> args, bool allow_cancel)
    {
        return Notify(api, args, allow_cancel);
    }

    [[nodiscard]] virtual bool HasFuncById(int /*hook_id*/, std::string_view api) const
    {
        return HasFunc(api);
    }

    virtual FuncCallResult FuncCallById(int /*hook_id*/, std::string_view api,
                                        std::span<const std::int64_t> args,
                                        const OriginalFunc& original = {})
    {
        return FuncCall(api, args, original);
    }
};

struct ScriptBridge
{
    std::vector<HookSpec> (*specs)();
    bool (*bind)(IModRuntime*);
    ModRecords records;
    VictoryFacts (*victory)();
    const ExtendedSdkOps* extended = nullptr;
};

class ModScriptRuntime final : public IModRuntime
{
public:
    ModScriptRuntime() = default;
    ~ModScriptRuntime() override = default;
    ModScriptRuntime(const ModScriptRuntime&) = delete;
    ModScriptRuntime& operator=(const ModScriptRuntime&) = delete;
    ModScriptRuntime(ModScriptRuntime&& other) noexcept;
    ModScriptRuntime& operator=(ModScriptRuntime&& other) noexcept;

    std::expected<void, std::string> AddMod(ModLoadRequest request);
    std::expected<void, std::string> ReloadMod(ModLoadRequest request);
    [[nodiscard]] bool NeedsFullReload(const ModLoadRequest& request) const;
    std::vector<ModLoadError> LoadAll(std::vector<ModLoadRequest> requests);
    bool RemoveMod(std::string_view id);
    void Clear();

    [[nodiscard]] int ResolveHookId(std::string_view api) override;
    [[nodiscard]] std::int64_t FilterById(int hook_id, std::string_view api, std::int64_t value,
                                          std::span<const std::int64_t> args, std::int64_t min,
                                          std::int64_t max) override;
    [[nodiscard]] bool NotifyById(int hook_id, std::string_view api,
                                  std::span<const std::int64_t> args, bool allow_cancel) override;
    [[nodiscard]] bool HasFuncById(int hook_id, std::string_view api) const override;
    [[nodiscard]] FuncCallResult FuncCallById(int hook_id, std::string_view api,
                                              std::span<const std::int64_t> args,
                                              const OriginalFunc& original = {}) override;
    [[nodiscard]] std::int64_t Filter(std::string_view api, std::int64_t value,
                                      std::span<const std::int64_t> args, std::int64_t min,
                                      std::int64_t max) override;
    [[nodiscard]] bool Notify(std::string_view api, std::span<const std::int64_t> args,
                              bool allow_cancel) override;
    [[nodiscard]] bool HasFunc(std::string_view api) const override;
    [[nodiscard]] FuncCallResult FuncCall(std::string_view api, std::span<const std::int64_t> args,
                                          const OriginalFunc& original = {}) override;
    [[nodiscard]] int Toggle(std::string_view api) const override;
    [[nodiscard]] std::int64_t Cap(std::string_view name, std::int64_t default_val) const override;
    [[nodiscard]] bool ScriptOpcode(int op, std::uint32_t ctx_addr) override;
    [[nodiscard]] std::span<const RowOverride> Rows(std::string_view table_api) const override;
    void EmitCustom(std::string_view event, std::string_view payload) override;

    [[nodiscard]] std::size_t ModCount() const { return m_mods.size(); }

    [[nodiscard]] std::string ActiveModDigest() const;
    [[nodiscard]] std::vector<ModInfo> LoadedMods() const;
    [[nodiscard]] Vm* FindVm(std::string_view id) const;
    [[nodiscard]] std::expected<std::string, std::string>
    CallModExport(std::string_view target_id, std::string_view name,
                  std::string_view encoded_args) const;
    [[nodiscard]] bool HasModExport(std::string_view target_id, std::string_view name) const;
    [[nodiscard]] std::vector<std::string> ListModExports(std::string_view target_id) const;

    [[nodiscard]] const DataStageState& DataStage() const { return *m_data_stage; }

    void RebuildDispatchTable();
    void RebuildTableCache();

private:
    struct LoadedMod
    {
        std::string id;
        std::string version;
        std::string settings_source;
        std::string data_source;
        std::string data_updates_source;
        std::string data_final_fixes_source;
        std::unique_ptr<Vm> vm;
    };

    struct HookDispatchSlot
    {
        std::vector<Vm*> filters;
        std::vector<Vm*> events;
        std::vector<Vm*> func_pre;
        std::vector<Vm*> func_replace;
        std::vector<Vm*> func_post;
    };

    struct StringHash : ankerl::unordered_dense::hash<std::string_view>
    {
        using is_transparent = void;
    };

    struct DispatchSnapshot
    {
        std::vector<HookDispatchSlot> by_id;
        ankerl::unordered_dense::map<std::string, int, StringHash, std::equal_to<>> api_to_id;
        ankerl::unordered_dense::map<int, std::vector<Vm*>> script_opcodes;
    };

    static FuncCallResult RunFuncPre(const HookDispatchSlot& slot, std::string_view api,
                                     std::span<const std::int64_t> args);
    static FuncCallResult RunFuncReplace(const HookDispatchSlot& slot, std::string_view api,
                                         std::span<const std::int64_t> args,
                                         const OriginalFunc& original);
    static std::int32_t RunFuncPost(const HookDispatchSlot& slot, std::string_view api,
                                    std::int32_t value, std::span<const std::int64_t> args);
    [[nodiscard]] int LookupOrRegisterId(std::string_view api);
    [[nodiscard]] std::shared_ptr<const DispatchSnapshot> ActiveSnapshot();
    void RegisterTableSpecs(std::span<const HookSpec> specs);
    void RebindCustomEmitters();
    [[nodiscard]] std::unique_ptr<Vm> CreateConfiguredVm(const ModLoadRequest& request,
                                                         std::string& error);
    [[nodiscard]] std::expected<std::unique_ptr<Vm>, std::string>
    BuildInitializedModVm(const ModLoadRequest& request);

    std::vector<LoadedMod> m_mods;
    std::vector<std::string> m_table_apis;
    std::map<std::string, std::vector<RowOverride>, std::less<>> m_merged_rows;
    ankerl::unordered_dense::map<std::string, int, StringHash, std::equal_to<>> m_registered_ids;
    std::vector<std::uint8_t> m_in_func;
    std::shared_ptr<const DispatchSnapshot> m_snapshot = std::make_shared<DispatchSnapshot>();
    std::unique_ptr<DataStageState> m_data_stage = std::make_unique<DataStageState>();
    unsigned m_emit_depth = 0U;
    bool m_dispatch_dirty = false;
};

}
