#include "engine/core/i18n/format.h"

#include "engine/core/i18n/locale_id.h"
#include "engine/core/i18n/nfc.h"
#include "engine/core/i18n/plural.h"
#include "engine/core/text/strings.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core::i18n
{
namespace
{

constexpr std::size_t kMaxFormatDepth = 8U;

struct PluralBranch
{
    bool is_exact = false;
    std::int64_t exact_value = 0;
    PluralCategory category = PluralCategory::Other;
    std::string_view body;
};

bool IsIdentChar(char ch) noexcept
{
    return core::string::IsAsciiAlnum(ch) || ch == '_' || ch == '-' || ch == '.';
}

bool ValidArgName(std::string_view name) noexcept
{
    if (name.empty())
    {
        return false;
    }
    for (const char ch : name)
    {
        if (!IsIdentChar(ch))
        {
            return false;
        }
    }
    return true;
}

const FormatArg* FindArg(std::span<const FormatArg> args, std::string_view name) noexcept
{
    for (const auto& arg : args)
    {
        if (arg.name == name)
        {
            return &arg;
        }
    }
    return nullptr;
}

// Finds the matching '}' for a '{' at `open_brace`, skipping escaped `\${` / `\#` sequences.
std::size_t FindMatchingBrace(std::string_view text, std::size_t open_brace) noexcept
{
    int depth = 0;
    for (std::size_t i = open_brace; i < text.size(); ++i)
    {
        if (text[i] == '\\' && i + 1U < text.size())
        {
            if (text[i + 1U] == '$' && i + 2U < text.size() && text[i + 2U] == '{')
            {
                i += 2U;
                continue;
            }
            if (text[i + 1U] == '#' || text[i + 1U] == '}')
            {
                ++i;
                continue;
            }
        }
        if (text[i] == '{')
        {
            ++depth;
        }
        else if (text[i] == '}')
        {
            --depth;
            if (depth == 0)
            {
                return i;
            }
        }
    }
    return std::string_view::npos;
}

bool ParsePluralBranches(std::string_view spec, std::vector<PluralBranch>& branches,
                         bool& has_other)
{
    branches.clear();
    has_other = false;
    std::size_t pos = 0U;
    while (pos < spec.size())
    {
        while (pos < spec.size() && core::string::IsAsciiSpace(spec[pos]))
        {
            ++pos;
        }
        if (pos >= spec.size())
        {
            break;
        }
        const std::size_t sel_start = pos;
        while (pos < spec.size() && !core::string::IsAsciiSpace(spec[pos]) && spec[pos] != '{')
        {
            ++pos;
        }
        const std::string_view selector = spec.substr(sel_start, pos - sel_start);
        while (pos < spec.size() && core::string::IsAsciiSpace(spec[pos]))
        {
            ++pos;
        }
        if (selector.empty() || pos >= spec.size() || spec[pos] != '{')
        {
            return false;
        }
        const std::size_t close = FindMatchingBrace(spec, pos);
        if (close == std::string_view::npos)
        {
            return false;
        }
        const std::string_view body = spec.substr(pos + 1U, close - pos - 1U);
        pos = close + 1U;

        PluralBranch branch{};
        branch.body = body;
        if (selector.starts_with('='))
        {
            const auto parsed = core::string::ParseInt<std::int64_t>(selector.substr(1U));
            if (!parsed)
            {
                return false;
            }
            branch.is_exact = true;
            branch.exact_value = *parsed;
        }
        else
        {
            const auto cat = ParsePluralCategory(selector);
            if (!cat)
            {
                return false;
            }
            branch.category = *cat;
            if (*cat == PluralCategory::Other)
            {
                has_other = true;
            }
        }
        branches.push_back(branch);
    }
    return has_other && !branches.empty();
}

const PluralBranch* SelectBranch(const std::vector<PluralBranch>& branches, const LocaleId& locale,
                                 std::int64_t count) noexcept
{
    for (const auto& branch : branches)
    {
        if (branch.is_exact && branch.exact_value == count)
        {
            return &branch;
        }
    }
    if (count == 0)
    {
        for (const auto& branch : branches)
        {
            if (!branch.is_exact && branch.category == PluralCategory::Zero)
            {
                return &branch;
            }
        }
    }
    const PluralCategory cat = SelectPluralCategory(locale, count);
    for (const auto& branch : branches)
    {
        if (!branch.is_exact && branch.category == cat)
        {
            return &branch;
        }
    }
    for (const auto& branch : branches)
    {
        if (!branch.is_exact && branch.category == PluralCategory::Other)
        {
            return &branch;
        }
    }
    return nullptr;
}

bool FormatSegment(std::string_view pattern, const LocaleId& locale,
                   std::span<const FormatArg> args, std::optional<std::int64_t> active_count,
                   std::size_t depth, std::string* out)
{
    if (depth > kMaxFormatDepth)
    {
        return false;
    }

    std::size_t pos = 0U;
    while (pos < pattern.size())
    {
        if (pattern[pos] == '\\')
        {
            if (pos + 2U < pattern.size() && pattern[pos + 1U] == '$' && pattern[pos + 2U] == '{')
            {
                if (out != nullptr)
                {
                    out->append("${");
                }
                pos += 3U;
                continue;
            }
            if (pos + 1U < pattern.size() && (pattern[pos + 1U] == '#' || pattern[pos + 1U] == '}'))
            {
                if (out != nullptr)
                {
                    out->push_back(pattern[pos + 1U]);
                }
                pos += 2U;
                continue;
            }
            if (out != nullptr)
            {
                out->push_back('\\');
            }
            ++pos;
            continue;
        }

        if (pattern[pos] == '#' && active_count.has_value())
        {
            if (out != nullptr)
            {
                core::string::AppendInt(*out, *active_count);
            }
            ++pos;
            continue;
        }

        if (pattern[pos] == '$' && pos + 1U < pattern.size() && pattern[pos + 1U] == '{')
        {
            const std::size_t close = FindMatchingBrace(pattern, pos + 1U);
            if (close == std::string_view::npos)
            {
                return false;
            }
            const std::string_view expr =
                core::string::TrimAscii(pattern.substr(pos + 2U, close - (pos + 2U)));
            pos = close + 1U;

            const std::size_t comma = expr.find(',');
            if (comma == std::string_view::npos)
            {
                if (!ValidArgName(expr))
                {
                    return false;
                }
                if (out != nullptr)
                {
                    const FormatArg* arg = FindArg(args, expr);
                    if (arg == nullptr)
                    {
                        return false;
                    }
                    if (arg->kind == FormatArg::Kind::String)
                    {
                        out->append(arg->string_value);
                    }
                    else
                    {
                        core::string::AppendInt(*out, arg->int_value);
                    }
                }
                continue;
            }

            const std::string_view arg_name = core::string::TrimAscii(expr.substr(0U, comma));
            if (!ValidArgName(arg_name))
            {
                return false;
            }
            const std::string_view rest = expr.substr(comma + 1U);
            const std::size_t second_comma = rest.find(',');
            if (second_comma == std::string_view::npos)
            {
                return false;
            }
            const std::string_view kind = core::string::TrimAscii(rest.substr(0U, second_comma));
            if (kind != "plural")
            {
                return false;
            }
            const std::string_view branches_spec = rest.substr(second_comma + 1U);
            std::vector<PluralBranch> branches;
            bool has_other = false;
            if (!ParsePluralBranches(branches_spec, branches, has_other))
            {
                return false;
            }

            // Validate every branch syntactically even when only one is selected.
            for (const auto& branch : branches)
            {
                if (!FormatSegment(branch.body, locale, args, 0, depth + 1U, nullptr))
                {
                    return false;
                }
            }

            if (out != nullptr)
            {
                const FormatArg* arg = FindArg(args, arg_name);
                if (arg == nullptr || arg->kind != FormatArg::Kind::Int)
                {
                    return false;
                }
                const PluralBranch* selected = SelectBranch(branches, locale, arg->int_value);
                if (selected == nullptr)
                {
                    return false;
                }
                if (!FormatSegment(selected->body, locale, args, arg->int_value, depth + 1U, out))
                {
                    return false;
                }
            }
            continue;
        }

        // Single-brace `{...}` tokens are preserved verbatim for adapter layers.
        if (out != nullptr)
        {
            out->push_back(pattern[pos]);
        }
        ++pos;
    }

    return true;
}

} // namespace

FormatResult FormatMessage(std::string_view pattern, const LocaleId& locale,
                           std::span<const FormatArg> args)
{
    FormatResult result;
    result.text.reserve(pattern.size());
    result.ok = FormatSegment(pattern, locale, args, std::nullopt, 0U, &result.text);
    if (!result.ok)
    {
        result.text.clear();
    }
    else
    {
        result.text = NormalizeNfc(result.text);
    }
    return result;
}

FormatResult FormatMessage(std::string_view pattern, std::string_view locale_tag,
                           std::span<const FormatArg> args)
{
    const auto parsed = LocaleId::Parse(locale_tag);
    return FormatMessage(pattern, parsed.value_or(LocaleId{}), args);
}

bool ValidateMessagePattern(std::string_view pattern) noexcept
{
    const LocaleId empty{};
    return FormatSegment(pattern, empty, {}, std::nullopt, 0U, nullptr);
}

} // namespace core::i18n
