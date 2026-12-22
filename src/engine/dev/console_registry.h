#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

enum class ConsoleSeverity : std::uint8_t
{
    Info = 0,
    Success,
    Warn,
    Error,
};

struct ConsoleLine
{
    ConsoleSeverity severity = ConsoleSeverity::Info;
    std::string text;
};

struct ConsoleCommandContext
{
    std::vector<std::string> args;
    std::string_view raw_args;
    std::vector<ConsoleLine>* out = nullptr;
    bool developer_mode = false;
    bool vanilla = false;
    bool hardcore = false;
};

struct ConsoleCommand
{
    std::string name;
    std::string usage;
    std::string summary;
    std::string category;
    bool dev_only = false;
    bool vanilla_blocked = false;
    std::function<std::vector<std::string>(std::string_view)> complete;
    std::function<void(ConsoleCommandContext&)> run;
};

struct CompletionResult
{
    std::string completed;
    std::vector<std::string> candidates;
};

class ConsoleRegistry
{
public:
    void Register(ConsoleCommand cmd);

    [[nodiscard]] const ConsoleCommand* Find(std::string_view name) const noexcept;

    [[nodiscard]] std::vector<const ConsoleCommand*> Commands() const;

    [[nodiscard]] static std::vector<std::string> Tokenize(std::string_view line);

    [[nodiscard]] bool Execute(std::string_view raw_line, ConsoleCommandContext& ctx) const;

    [[nodiscard]] CompletionResult Complete(std::string_view line, bool dev_mode,
                                            bool vanilla) const;

    [[nodiscard]] std::vector<ConsoleLine> FormatHelp(std::string_view topic, bool dev_mode,
                                                      bool vanilla) const;

private:
    [[nodiscard]] CompletionResult CompleteCommandName(std::string_view prefix, bool dev_mode,
                                                       bool vanilla) const;
    [[nodiscard]] CompletionResult CompleteCommandArgs(std::string_view line,
                                                       std::string_view cmd_name,
                                                       std::size_t after_cmd, bool dev_mode,
                                                       bool vanilla) const;
    [[nodiscard]] static std::vector<ConsoleLine> FormatCommandHelp(const ConsoleCommand& cmd,
                                                                    bool dev_mode, bool vanilla);
    [[nodiscard]] std::vector<ConsoleLine> FormatCategoryHelp(std::string_view category,
                                                              bool dev_mode, bool vanilla) const;

    std::vector<ConsoleCommand> m_commands;
};

} // namespace runtime
