#include "games/bof3/text/text_formats.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace bof3
{
namespace
{

bool IsFlagChar(char ch) noexcept
{
    // Space is intentionally excluded so prose like "50% damage" is never misparsed as "% d".
    return ch == '-' || ch == '+' || ch == '#' || ch == '0';
}

bool IsDigitChar(char ch) noexcept
{
    return ch >= '0' && ch <= '9';
}

bool IsConversionChar(char ch) noexcept
{
    switch (ch)
    {
    case 'd':
    case 'i':
    case 'u':
    case 'o':
    case 'x':
    case 'X':
    case 'f':
    case 'F':
    case 'e':
    case 'E':
    case 'g':
    case 'G':
    case 'a':
    case 'A':
    case 'c':
    case 's':
    case 'p':
    case 'n':
        return true;
    default:
        return false;
    }
}

bool TryParseSpecifier(std::string_view text, std::size_t start, PrintfSpecifier& out,
                       std::size_t& end)
{
    std::size_t pos = start + 1U;
    if (pos >= text.size())
    {
        return false;
    }

    const std::size_t flags_start = pos;
    while (pos < text.size() && IsFlagChar(text[pos]))
    {
        ++pos;
    }
    const std::size_t flags_end = pos;

    const std::size_t width_start = pos;
    if (pos < text.size() && text[pos] == '*')
    {
        ++pos;
    }
    else
    {
        while (pos < text.size() && IsDigitChar(text[pos]))
        {
            ++pos;
        }
    }
    const std::size_t width_end = pos;

    std::size_t prec_start = pos;
    std::size_t prec_end = pos;
    if (pos < text.size() && text[pos] == '.')
    {
        ++pos;
        prec_start = pos;
        if (pos < text.size() && text[pos] == '*')
        {
            ++pos;
        }
        else
        {
            while (pos < text.size() && IsDigitChar(text[pos]))
            {
                ++pos;
            }
        }
        prec_end = pos;
    }

    const std::size_t len_start = pos;
    if (pos < text.size())
    {
        const char ch = text[pos];
        if ((ch == 'h' || ch == 'l') && pos + 1U < text.size() && text[pos + 1U] == ch)
        {
            pos += 2U;
        }
        else if (ch == 'h' || ch == 'l' || ch == 'j' || ch == 'z' || ch == 't' || ch == 'L')
        {
            ++pos;
        }
    }
    const std::size_t len_end = pos;

    if (pos >= text.size() || !IsConversionChar(text[pos]))
    {
        return false;
    }

    const char conv = text[pos];
    end = pos + 1U;
    out = PrintfSpecifier{
        .token = std::string(text.substr(start, end - start)),
        .flags = std::string(text.substr(flags_start, flags_end - flags_start)),
        .width = std::string(text.substr(width_start, width_end - width_start)),
        .precision = std::string(text.substr(prec_start, prec_end - prec_start)),
        .length = std::string(text.substr(len_start, len_end - len_start)),
        .conversion = conv,
    };
    return true;
}

} // namespace

std::vector<PrintfSpecifier> ExtractPrintfSpecifiers(std::string_view text)
{
    std::vector<PrintfSpecifier> result;
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        if (text[pos] == '{')
        {
            const std::size_t close = text.find('}', pos + 1U);
            if (close == std::string_view::npos)
            {
                break;
            }
            pos = close + 1U;
            continue;
        }
        if (text[pos] != '%')
        {
            ++pos;
            continue;
        }
        if (pos + 1U < text.size() && text[pos + 1U] == '%')
        {
            pos += 2U;
            continue;
        }
        PrintfSpecifier spec;
        std::size_t next = pos + 1U;
        if (TryParseSpecifier(text, pos, spec, next))
        {
            result.push_back(std::move(spec));
            pos = next;
        }
        else
        {
            ++pos;
        }
    }
    return result;
}

bool SamePrintfSpecifiers(std::string_view original, std::string_view translated)
{
    return ExtractPrintfSpecifiers(original) == ExtractPrintfSpecifiers(translated);
}

std::string FormatPrintfSpecifiers(std::string_view text)
{
    const auto specs = ExtractPrintfSpecifiers(text);
    std::string out;
    for (const auto& spec : specs)
    {
        if (!out.empty())
        {
            out.push_back(' ');
        }
        out.append(spec.token);
    }
    return out;
}

} // namespace bof3
