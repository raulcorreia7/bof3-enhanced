#include "engine/core/toml/toml.h"

#include "engine/core/text/strings.h"

#include <cmath>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>

namespace core::toml
{

namespace
{
constexpr unsigned char kPrintableMin = 0x20U;
constexpr unsigned char kAsciiDel = 0x7FU;
} // namespace

void AppendString(std::string& out, std::string_view text)
{
    constexpr char kHexDigits[] = "0123456789ABCDEF";
    out.push_back('"');
    for (const char ch : text)
    {
        switch (ch)
        {
        case '\\':
            out.append("\\\\");
            break;
        case '"':
            out.append("\\\"");
            break;
        case '\b':
            out.append("\\b");
            break;
        case '\f':
            out.append("\\f");
            break;
        case '\n':
            out.append("\\n");
            break;
        case '\r':
            out.append("\\r");
            break;
        case '\t':
            out.append("\\t");
            break;
        default:
        {
            const auto byte = static_cast<unsigned char>(ch);
            if (byte < kPrintableMin || byte == kAsciiDel)
            {
                out.append("\\u00");
                out.push_back(kHexDigits[(byte >> 4U) & 0x0FU]);
                out.push_back(kHexDigits[byte & 0x0FU]);
            }
            else
            {
                out.push_back(ch);
            }
            break;
        }
        }
    }
    out.push_back('"');
}

void AppendLiteralOrBasicString(std::string& out, std::string_view text)
{
    bool literal_ok = true;
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (ch == '\'' || ch == '\\' || byte < kPrintableMin || byte == kAsciiDel)
        {
            literal_ok = false;
            break;
        }
    }
    if (literal_ok)
    {
        out.push_back('\'');
        out.append(text);
        out.push_back('\'');
        return;
    }
    AppendString(out, text);
}

void AppendKey(std::string& out, std::string_view key)
{
    bool bare = !key.empty();
    for (const char ch : key)
    {
        if (!core::string::IsAsciiAlnum(ch) && ch != '_' && ch != '-')
        {
            bare = false;
            break;
        }
    }
    if (bare)
    {
        out.append(key);
    }
    else
    {
        AppendString(out, key);
    }
}

void AppendFloat(std::string& out, double value)
{
    if (std::isnan(value))
    {
        out.append("nan");
        return;
    }
    if (std::isinf(value))
    {
        out.append(value < 0.0 ? "-inf" : "inf");
        return;
    }
    std::string text = std::format("{:.15g}", value);
    if (text.find('.') == std::string::npos && text.find('e') == std::string::npos &&
        text.find('E') == std::string::npos)
    {
        text += ".0";
    }
    out.append(text);
}

std::string FormatStringList(std::span<const std::string> items)
{
    std::string out;
    out.push_back('[');
    for (std::size_t i = 0U; i < items.size(); ++i)
    {
        if (i > 0U)
        {
            out.append(", ");
        }
        AppendString(out, items[i]);
    }
    out.push_back(']');
    return out;
}

} // namespace core::toml
