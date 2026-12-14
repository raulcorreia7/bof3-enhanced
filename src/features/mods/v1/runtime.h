#pragma once

#include "features/mods/v1/vm.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace modding::v1
{

struct ModLoadRequest
{
    std::string id{};
    std::string version{};
    std::string control_source{};
    std::string data_source{};
    VmConfig config{};
};

class CModRuntime final
{
public:
    std::expected<void, std::string> AddMod(ModLoadRequest request);
    bool RemoveMod(std::string_view id);
    void Clear();

    [[nodiscard]] std::int64_t Filter(std::string_view api, std::int64_t value,
                                      std::span<const std::int64_t> args, std::int64_t min,
                                      std::int64_t max);
    [[nodiscard]] bool Notify(std::string_view api, std::span<const std::int64_t> args,
                              bool allow_cancel);
    [[nodiscard]] FuncCallResult FuncCall(std::string_view api, std::span<const std::int64_t> args,
                                          const OriginalFunc& original = {});
    [[nodiscard]] int Toggle(std::string_view api) const;
    [[nodiscard]] std::span<const RowOverride> Rows(std::string_view table_api) const;

    [[nodiscard]] std::size_t ModCount() const { return m_mods.size(); }

    [[nodiscard]] std::string ActiveModDigest() const;
    [[nodiscard]] Vm* FindVm(std::string_view id) const;

private:
    struct LoadedMod
    {
        std::string id;
        std::string version;
        std::unique_ptr<Vm> vm;
    };

    FuncCallResult RunFuncPre(std::string_view api, std::span<const std::int64_t> args);
    FuncCallResult RunFuncReplace(std::string_view api, std::span<const std::int64_t> args,
                                  const OriginalFunc& original);
    std::int32_t RunFuncPost(std::string_view api, std::int32_t value,
                             std::span<const std::int64_t> args);
    void RegisterTableSpecs(std::span<const HookSpec> specs);
    void RebuildTableCache();

    std::vector<LoadedMod> m_mods;
    std::vector<std::string> m_table_apis;
    std::map<std::string, std::vector<RowOverride>, std::less<>> m_merged_rows;
    std::map<std::string, bool, std::less<>> m_in_func;
};

}
