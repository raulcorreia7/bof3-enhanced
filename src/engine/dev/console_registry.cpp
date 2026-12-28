#include "engine/dev/console_registry.h"

#include "engine/core/text/strings.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

[[nodiscard]] bool IsSpace(char ch) noexcept
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

[[nodiscard]] bool IsCommandAllowed(const ConsoleCommand& cmd, bool dev_mode, bool vanilla) noexcept
{
    if (cmd.vanilla_blocked && vanilla)
    {
        return false;
    }
    return !cmd.dev_only || dev_mode;
}

void PushLine(std::vector<ConsoleLine>* out, ConsoleSeverity severity, std::string text)
{
    if (out != nullptr)
    {
        out->push_back(ConsoleLine{.severity = severity, .text = std::move(text)});
    }
}

[[nodiscard]] char DecodeEscape(char next) noexcept
{
    if (next == 'n')
    {
        return '\n';
    }
    if (next == 't')
    {
        return '\t';
    }
    return next;
}

bool UpdateQuoteState(char ch, char& quote) noexcept
{
    if (quote == '\0' && (ch == '"' || ch == '\''))
    {
        quote = ch;
        return true;
    }
    if (quote != '\0' && ch == quote)
    {
        quote = '\0';
        return true;
    }
    return false;
}

std::string ReadToken(std::string_view line, std::size_t& index)
{
    std::string token;
    char quote = '\0';
    while (index < line.size())
    {
        const char ch = line[index++];
        if (quote == '\0' && IsSpace(ch))
        {
            break;
        }
        if (UpdateQuoteState(ch, quote))
        {
            continue;
        }
        if (ch == '\\' && quote != '\'' && index < line.size())
        {
            token.push_back(DecodeEscape(line[index++]));
            continue;
        }
        token.push_back(ch);
    }
    return token;
}

[[nodiscard]] std::size_t FindFirstTokenEnd(std::string_view line, std::size_t start) noexcept
{
    std::size_t i = start;
    char quote = '\0';
    while (i < line.size())
    {
        const char ch = line[i];
        if (quote == '\0' && IsSpace(ch))
        {
            return i;
        }
        if (ch == '\\' && quote != '\'' && i + 1U < line.size())
        {
            i += 2U;
            continue;
        }
        (void)UpdateQuoteState(ch, quote);
        ++i;
    }
    return i;
}

[[nodiscard]] std::string_view ExtractRawArgs(std::string_view raw_line) noexcept
{
    std::size_t start = 0U;
    while (start < raw_line.size() && IsSpace(raw_line[start]))
    {
        ++start;
    }
    std::size_t end = FindFirstTokenEnd(raw_line, start);
    while (end < raw_line.size() && IsSpace(raw_line[end]))
    {
        ++end;
    }
    return raw_line.substr(end);
}

[[nodiscard]] std::string LongestCommonPrefix(std::span<const std::string> items)
{
    if (items.empty())
    {
        return {};
    }
    std::string prefix = items.front();
    for (std::size_t i = 1U; i < items.size(); ++i)
    {
        const std::string& cur = items[i];
        std::size_t len = 0U;
        const std::size_t limit = std::min(prefix.size(), cur.size());
        while (len < limit && prefix[len] == cur[len])
        {
            ++len;
        }
        prefix.resize(len);
        if (prefix.empty())
        {
            break;
        }
    }
    return prefix;
}

[[nodiscard]] std::string FormatCommandSummaryLine(const ConsoleCommand& cmd)
{
    const std::string_view head = cmd.usage.empty() ? std::string_view(cmd.name) : cmd.usage;
    if (cmd.summary.empty())
    {
        return std::string(head);
    }
    return std::format("{} - {}", head, cmd.summary);
}

[[nodiscard]] std::string FormatGateReason(const ConsoleCommand& cmd, bool vanilla)
{
    if (cmd.vanilla_blocked && vanilla)
    {
        return std::format("{} is disabled in vanilla mode", cmd.name);
    }
    return std::format("{} requires developer mode", cmd.name);
}

} // namespace

void ConsoleRegistry::Register(ConsoleCommand cmd)
{
    cmd.name = core::string::LowerAscii(core::string::TrimAscii(cmd.name));
    if (cmd.name.empty())
    {
        return;
    }
    const auto it = std::ranges::find_if(m_commands, [&cmd](const ConsoleCommand& existing)
                                         { return existing.name == cmd.name; });
    if (it != m_commands.end())
    {
        *it = std::move(cmd);
        return;
    }
    m_commands.push_back(std::move(cmd));
    std::ranges::sort(m_commands, [](const ConsoleCommand& a, const ConsoleCommand& b)
                      { return a.name < b.name; });
}

const ConsoleCommand* ConsoleRegistry::Find(std::string_view name) const noexcept
{
    const std::string_view trimmed = core::string::TrimAscii(name);
    for (const ConsoleCommand& cmd : m_commands)
    {
        if (core::string::EqualsIgnoreCaseAscii(cmd.name, trimmed))
        {
            return &cmd;
        }
    }
    return nullptr;
}

std::vector<const ConsoleCommand*> ConsoleRegistry::Commands() const
{
    std::vector<const ConsoleCommand*> out;
    out.reserve(m_commands.size());
    for (const ConsoleCommand& cmd : m_commands)
    {
        out.push_back(&cmd);
    }
    return out;
}

std::vector<std::string> ConsoleRegistry::Tokenize(std::string_view line)
{
    std::vector<std::string> tokens;
    std::size_t index = 0U;
    while (index < line.size())
    {
        while (index < line.size() && IsSpace(line[index]))
        {
            ++index;
        }
        if (index >= line.size())
        {
            break;
        }
        tokens.push_back(ReadToken(line, index));
    }
    return tokens;
}

bool ConsoleRegistry::Execute(std::string_view raw_line, ConsoleCommandContext& ctx) const
{
    const std::vector<std::string> tokens = Tokenize(raw_line);
    if (tokens.empty())
    {
        return false;
    }
    const ConsoleCommand* cmd = Find(tokens.front());
    if (cmd == nullptr)
    {
        PushLine(ctx.out, ConsoleSeverity::Error, std::format("unknown command: {}", tokens[0]));
        return false;
    }
    if (!IsCommandAllowed(*cmd, ctx.developer_mode, ctx.vanilla))
    {
        PushLine(ctx.out, ConsoleSeverity::Error, FormatGateReason(*cmd, ctx.vanilla));
        return false;
    }
    ctx.args = tokens;
    ctx.raw_args = ExtractRawArgs(raw_line);
    if (cmd->run)
    {
        cmd->run(ctx);
    }
    return true;
}

CompletionResult ConsoleRegistry::CompleteCommandName(std::string_view prefix, bool dev_mode,
                                                      bool vanilla) const
{
    CompletionResult result{.completed = std::string(prefix), .candidates = {}};
    for (const ConsoleCommand& cmd : m_commands)
    {
        if (IsCommandAllowed(cmd, dev_mode, vanilla) &&
            core::string::StartsWithIgnoreCaseAscii(cmd.name, prefix))
        {
            result.candidates.push_back(cmd.name);
        }
    }
    if (!result.candidates.empty())
    {
        result.completed = LongestCommonPrefix(result.candidates);
    }
    return result;
}

CompletionResult ConsoleRegistry::CompleteCommandArgs(std::string_view line,
                                                      std::string_view cmd_name,
                                                      std::size_t after_cmd, bool dev_mode,
                                                      bool vanilla) const
{
    CompletionResult result{.completed = std::string(line), .candidates = {}};
    const ConsoleCommand* cmd = Find(cmd_name);
    if (cmd == nullptr || !IsCommandAllowed(*cmd, dev_mode, vanilla) || !cmd->complete)
    {
        return result;
    }
    std::size_t split = line.size();
    while (split > after_cmd && !IsSpace(line[split - 1U]))
    {
        --split;
    }
    const std::string_view arg_prefix = line.substr(split);
    std::vector<std::string> candidates = cmd->complete(arg_prefix);
    std::ranges::sort(candidates);
    if (candidates.empty())
    {
        return result;
    }
    result.completed = std::string(line.substr(0U, split)) + LongestCommonPrefix(candidates);
    result.candidates = std::move(candidates);
    return result;
}

CompletionResult ConsoleRegistry::Complete(std::string_view line, bool dev_mode, bool vanilla) const
{
    std::size_t start = 0U;
    while (start < line.size() && IsSpace(line[start]))
    {
        ++start;
    }
    const std::size_t cmd_end = FindFirstTokenEnd(line, start);
    if (cmd_end >= line.size())
    {
        return CompleteCommandName(line.substr(start), dev_mode, vanilla);
    }
    return CompleteCommandArgs(line, line.substr(start, cmd_end - start), cmd_end, dev_mode,
                               vanilla);
}

std::vector<ConsoleLine> ConsoleRegistry::FormatCommandHelp(const ConsoleCommand& cmd,
                                                            bool dev_mode, bool vanilla)
{
    std::vector<ConsoleLine> lines;
    if (!IsCommandAllowed(cmd, dev_mode, vanilla))
    {
        PushLine(&lines, ConsoleSeverity::Warn, FormatGateReason(cmd, vanilla));
        return lines;
    }
    PushLine(&lines, ConsoleSeverity::Info, FormatCommandSummaryLine(cmd));
    if (!cmd.category.empty())
    {
        PushLine(&lines, ConsoleSeverity::Info, std::format("category: {}", cmd.category));
    }
    return lines;
}

std::vector<ConsoleLine> ConsoleRegistry::FormatCategoryHelp(std::string_view category,
                                                             bool dev_mode, bool vanilla) const
{
    std::vector<ConsoleLine> lines;
    for (const ConsoleCommand& cmd : m_commands)
    {
        if (IsCommandAllowed(cmd, dev_mode, vanilla) &&
            core::string::EqualsIgnoreCaseAscii(cmd.category, category))
        {
            PushLine(&lines, ConsoleSeverity::Info, FormatCommandSummaryLine(cmd));
        }
    }
    return lines;
}

std::vector<ConsoleLine> ConsoleRegistry::FormatHelp(std::string_view topic, bool dev_mode,
                                                     bool vanilla) const
{
    const std::string_view trimmed = core::string::TrimAscii(topic);
    if (trimmed.empty())
    {
        std::vector<ConsoleLine> lines;
        for (const ConsoleCommand& cmd : m_commands)
        {
            if (IsCommandAllowed(cmd, dev_mode, vanilla))
            {
                PushLine(&lines, ConsoleSeverity::Info, FormatCommandSummaryLine(cmd));
            }
        }
        return lines;
    }
    if (const ConsoleCommand* cmd = Find(trimmed))
    {
        return FormatCommandHelp(*cmd, dev_mode, vanilla);
    }
    std::vector<ConsoleLine> cat_lines = FormatCategoryHelp(trimmed, dev_mode, vanilla);
    if (!cat_lines.empty())
    {
        return cat_lines;
    }
    return {ConsoleLine{.severity = ConsoleSeverity::Error,
                        .text = std::format("unknown help topic: {}", trimmed)}};
}

} // namespace runtime
