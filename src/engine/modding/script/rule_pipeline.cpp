#include "engine/modding/script/rule_pipeline.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace modding
{
namespace
{
constexpr std::size_t kMaxRuleExecutionDepth = 16U;
} // namespace

void RulePipelineRegistry::SortPipeline(Pipeline& pipeline)
{
    if (pipeline.sorted)
    {
        return;
    }
    std::ranges::stable_sort(pipeline.rules,
                             [](const Entry& a, const Entry& b)
                             {
                                 if (a.stage != b.stage)
                                 {
                                     return static_cast<std::uint8_t>(a.stage) <
                                            static_cast<std::uint8_t>(b.stage);
                                 }
                                 if (a.priority != b.priority)
                                 {
                                     return a.priority < b.priority;
                                 }
                                 if (a.owner != b.owner)
                                 {
                                     return a.owner < b.owner;
                                 }
                                 return a.rule_id < b.rule_id;
                             });
    pipeline.sorted = true;
}

std::expected<void, std::string> RulePipelineRegistry::Add(std::string_view pipeline,
                                                           std::string_view owner,
                                                           std::string_view rule_id,
                                                           RuleStage stage, std::int32_t priority,
                                                           RuleExecutor executor)
{
    if (pipeline.empty())
    {
        return std::unexpected("rule pipeline name cannot be empty");
    }
    if (rule_id.empty())
    {
        return std::unexpected("rule id cannot be empty");
    }
    if (!executor)
    {
        return std::unexpected("rule callback cannot be empty");
    }
    auto& pipe = m_pipelines[std::string(pipeline)];
    const auto existing = std::ranges::find_if(
        pipe.rules, [&](const Entry& e) { return e.owner == owner && e.rule_id == rule_id; });
    if (existing != pipe.rules.end())
    {
        existing->stage = stage;
        existing->priority = priority;
        existing->executor = std::move(executor);
    }
    else
    {
        pipe.rules.push_back(Entry{
            .owner = std::string(owner),
            .rule_id = std::string(rule_id),
            .stage = stage,
            .priority = priority,
            .executor = std::move(executor),
        });
    }
    pipe.sorted = false;
    return {};
}

bool RulePipelineRegistry::Remove(std::string_view pipeline, std::string_view owner,
                                  std::string_view rule_id)
{
    const auto it = m_pipelines.find(pipeline);
    if (it == m_pipelines.end())
    {
        return false;
    }
    std::size_t erased = 0U;
    if (!owner.empty())
    {
        erased = std::erase_if(it->second.rules, [&](const Entry& e)
                               { return e.rule_id == rule_id && e.owner == owner; });
    }
    if (erased == 0U)
    {
        erased =
            std::erase_if(it->second.rules, [&](const Entry& e) { return e.rule_id == rule_id; });
    }
    if (it->second.rules.empty())
    {
        m_pipelines.erase(it);
    }
    return erased > 0U;
}

std::size_t RulePipelineRegistry::RemoveByOwner(std::string_view owner)
{
    std::size_t total = 0U;
    for (auto it = m_pipelines.begin(); it != m_pipelines.end();)
    {
        total +=
            std::erase_if(it->second.rules, [owner](const Entry& e) { return e.owner == owner; });
        if (it->second.rules.empty())
        {
            it = m_pipelines.erase(it);
        }
        else
        {
            ++it;
        }
    }
    return total;
}

void RulePipelineRegistry::Clear()
{
    m_pipelines.clear();
}

std::expected<RuleResult, std::string>
RulePipelineRegistry::Execute(std::string_view pipeline, double initial_value, std::string_view tag,
                              const std::map<std::string, double, std::less<>>& params)
{
    if (m_context_stack.size() >= kMaxRuleExecutionDepth)
    {
        return std::unexpected("rule execution depth limit exceeded");
    }
    const auto it = m_pipelines.find(pipeline);
    if (it == m_pipelines.end() || it->second.rules.empty())
    {
        return RuleResult{.value = initial_value, .cancelled = false};
    }
    SortPipeline(it->second);
    // Snapshot executors so live rules.add/rules.remove during execution never invalidate
    // iterators.
    const std::vector<Entry> snapshot = it->second.rules;

    m_context_stack.push_back(RuleContext{.tag = std::string(tag), .params = params});

    struct PopGuard
    {
        std::vector<RuleContext>& stack;

        ~PopGuard() { stack.pop_back(); }
    } guard{m_context_stack};

    RuleResult current{.value = initial_value, .cancelled = false};
    for (const Entry& entry : snapshot)
    {
        if (current.cancelled && entry.stage != RuleStage::After)
        {
            continue;
        }
        if (!entry.executor)
        {
            continue;
        }
        auto step = entry.executor(current.value, current.cancelled);
        if (!step)
        {
            return std::unexpected(std::move(step.error()));
        }
        current = *step;
    }
    return current;
}

std::optional<double> RulePipelineRegistry::ActiveParam(std::string_view name) const noexcept
{
    if (m_context_stack.empty())
    {
        return std::nullopt;
    }
    const auto& params = m_context_stack.back().params;
    const auto it = params.find(name);
    return it == params.end() ? std::nullopt : std::optional<double>(it->second);
}

std::optional<std::string_view> RulePipelineRegistry::ActiveTag() const noexcept
{
    if (m_context_stack.empty() || m_context_stack.back().tag.empty())
    {
        return std::nullopt;
    }
    return std::string_view(m_context_stack.back().tag);
}

std::vector<std::string> RulePipelineRegistry::ListPipelines() const
{
    std::vector<std::string> out;
    out.reserve(m_pipelines.size());
    for (const auto& [name, pipe] : m_pipelines)
    {
        if (!pipe.rules.empty())
        {
            out.push_back(name);
        }
    }
    return out;
}

std::vector<RuleInfo> RulePipelineRegistry::ListRules(std::string_view pipeline) const
{
    std::vector<RuleInfo> out;
    const auto it = m_pipelines.find(pipeline);
    if (it == m_pipelines.end())
    {
        return out;
    }
    std::vector<Entry> copy = it->second.rules;
    if (!it->second.sorted)
    {
        Pipeline temp{.rules = std::move(copy), .sorted = false};
        SortPipeline(temp);
        copy = std::move(temp.rules);
    }
    out.reserve(copy.size());
    for (const Entry& e : copy)
    {
        out.push_back(RuleInfo{
            .pipeline = std::string(pipeline),
            .rule_id = e.rule_id,
            .owner = e.owner,
            .stage = e.stage,
            .priority = e.priority,
        });
    }
    return out;
}

} // namespace modding
