#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace modding
{

enum class RuleStage : std::uint8_t
{
    Before = 0,
    Resolve = 1,
    After = 2,
};

[[nodiscard]] constexpr std::optional<RuleStage> ParseRuleStage(std::string_view stage) noexcept
{
    if (stage == "before")
    {
        return RuleStage::Before;
    }
    if (stage == "resolve")
    {
        return RuleStage::Resolve;
    }
    if (stage == "after")
    {
        return RuleStage::After;
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::string_view RuleStageName(RuleStage stage) noexcept
{
    switch (stage)
    {
    case RuleStage::Before:
        return "before";
    case RuleStage::Resolve:
        return "resolve";
    case RuleStage::After:
        return "after";
    }
    return "resolve";
}

struct RuleResult
{
    double value = 0.0;
    bool cancelled = false;
};

struct RuleContext
{
    std::string tag;
    std::map<std::string, double, std::less<>> params;
};

using RuleExecutor =
    std::function<std::expected<RuleResult, std::string>(double value, bool cancelled)>;

struct RuleInfo
{
    std::string pipeline;
    std::string rule_id;
    std::string owner;
    RuleStage stage = RuleStage::Resolve;
    std::int32_t priority = 0;
};

class RulePipelineRegistry final
{
public:
    RulePipelineRegistry() = default;
    ~RulePipelineRegistry() = default;
    RulePipelineRegistry(const RulePipelineRegistry&) = delete;
    RulePipelineRegistry& operator=(const RulePipelineRegistry&) = delete;
    RulePipelineRegistry(RulePipelineRegistry&&) noexcept = default;
    RulePipelineRegistry& operator=(RulePipelineRegistry&&) noexcept = default;

    std::expected<void, std::string> Add(std::string_view pipeline, std::string_view owner,
                                         std::string_view rule_id, RuleStage stage,
                                         std::int32_t priority, RuleExecutor executor);
    bool Remove(std::string_view pipeline, std::string_view owner, std::string_view rule_id);
    std::size_t RemoveByOwner(std::string_view owner);
    void Clear();

    std::expected<RuleResult, std::string>
    Execute(std::string_view pipeline, double initial_value, std::string_view tag = {},
            const std::map<std::string, double, std::less<>>& params = {});

    [[nodiscard]] std::optional<double> ActiveParam(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<std::string_view> ActiveTag() const noexcept;

    [[nodiscard]] std::vector<std::string> ListPipelines() const;
    [[nodiscard]] std::vector<RuleInfo> ListRules(std::string_view pipeline) const;

private:
    struct Entry
    {
        std::string owner;
        std::string rule_id;
        RuleStage stage = RuleStage::Resolve;
        std::int32_t priority = 0;
        RuleExecutor executor;
    };

    struct Pipeline
    {
        std::vector<Entry> rules;
        bool sorted = true;
    };

    static void SortPipeline(Pipeline& pipeline);

    std::map<std::string, Pipeline, std::less<>> m_pipelines;
    std::vector<RuleContext> m_context_stack;
};

} // namespace modding
