#pragma once

// Header-only serializer adapters for toml++ tables/arrays, built on core::toml and core::json.
// Include only from translation units that already depend on tomlpp.

#include "engine/core/json/json.h"
#include "engine/core/text/strings.h"
#include "engine/core/toml/toml.h"
#include <toml++/toml.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace core::toml
{

enum class StringQuoteStyle : std::uint8_t
{
    Basic,
    PreferLiteral,
};

namespace detail
{

inline constexpr int kMinutesPerHour = 60;
inline constexpr std::size_t kDefaultTableReserve = 1024U;
inline constexpr std::size_t kDefaultJsonReserve = 4096U;

inline void AppendStyledString(std::string& out, std::string_view text, StringQuoteStyle quotes)
{
    if (quotes == StringQuoteStyle::PreferLiteral)
    {
        AppendLiteralOrBasicString(out, text);
    }
    else
    {
        AppendString(out, text);
    }
}

inline void AppendDate(std::string& out, const ::toml::date& d)
{
    out.append(std::format("{:04}-{:02}-{:02}", d.year, d.month, d.day));
}

inline void AppendTime(std::string& out, const ::toml::time& t)
{
    out.append(std::format("{:02}:{:02}:{:02}", t.hour, t.minute, t.second));
    if (t.nanosecond != 0U)
    {
        out.append(std::format(".{:09}", t.nanosecond));
    }
}

inline void AppendDateTime(std::string& out, const ::toml::date_time& dt)
{
    AppendDate(out, dt.date);
    out.push_back('T');
    AppendTime(out, dt.time);
    if (!dt.offset)
    {
        return;
    }
    const int mins = dt.offset->minutes;
    if (mins == 0)
    {
        out.push_back('Z');
        return;
    }
    const int abs_mins = mins < 0 ? -mins : mins;
    out.append(std::format("{}{:02}:{:02}", mins < 0 ? '-' : '+', abs_mins / kMinutesPerHour,
                           abs_mins % kMinutesPerHour));
}

inline void AppendInlineValue(std::string& out, const ::toml::node& node, StringQuoteStyle quotes);

inline void AppendInlineTable(std::string& out, const ::toml::table& tbl, StringQuoteStyle quotes)
{
    out.append("{ ");
    bool first = true;
    for (const auto& [k, v] : tbl)
    {
        if (!first)
        {
            out.append(", ");
        }
        first = false;
        AppendKey(out, k.str());
        out.append(" = ");
        AppendInlineValue(out, v, quotes);
    }
    out.append(" }");
}

inline void AppendArrayImpl(std::string& out, const ::toml::array& arr, StringQuoteStyle quotes)
{
    out.push_back('[');
    for (std::size_t i = 0U; i < arr.size(); ++i)
    {
        if (i > 0U)
        {
            out.append(", ");
        }
        AppendInlineValue(out, arr[i], quotes);
    }
    out.push_back(']');
}

inline bool AppendScalarValue(std::string& out, const ::toml::node& node, bool json_mode,
                              StringQuoteStyle quotes)
{
    if (const auto* b = node.as_boolean())
    {
        out.append(b->get() ? "true" : "false");
        return true;
    }
    if (const auto* i = node.as_integer())
    {
        core::string::AppendInt(out, i->get());
        return true;
    }
    if (const auto* f = node.as_floating_point())
    {
        const double val = f->get();
        if (json_mode && !std::isfinite(val))
        {
            out.append("null");
        }
        else
        {
            AppendFloat(out, val);
        }
        return true;
    }
    if (const auto* s = node.as_string())
    {
        if (json_mode)
        {
            out.push_back('"');
            core::json::AppendEscaped(out, s->get());
            out.push_back('"');
        }
        else
        {
            AppendStyledString(out, s->get(), quotes);
        }
        return true;
    }
    return false;
}

inline void AppendInlineValue(std::string& out, const ::toml::node& node, StringQuoteStyle quotes)
{
    if (AppendScalarValue(out, node, false, quotes))
    {
        return;
    }
    if (const auto* a = node.as_array())
    {
        AppendArrayImpl(out, *a, quotes);
    }
    else if (const auto* t = node.as_table())
    {
        AppendInlineTable(out, *t, quotes);
    }
    else if (const auto* d = node.as_date())
    {
        AppendDate(out, d->get());
    }
    else if (const auto* tm = node.as_time())
    {
        AppendTime(out, tm->get());
    }
    else if (const auto* dt = node.as_date_time())
    {
        AppendDateTime(out, dt->get());
    }
}

inline void AppendTableSection(std::string& out, const ::toml::table& tbl, std::string_view prefix,
                               StringQuoteStyle quotes)
{
    bool has_scalars = false;
    bool has_subtables = false;
    for (const auto& [k, v] : tbl)
    {
        (void)k;
        if (v.is_table())
        {
            has_subtables = true;
        }
        else
        {
            has_scalars = true;
        }
    }
    if (!prefix.empty() && (has_scalars || !has_subtables))
    {
        if (!out.empty())
        {
            out.push_back('\n');
        }
        out.push_back('[');
        out.append(prefix);
        out.append("]\n");
    }
    for (const auto& [k, v] : tbl)
    {
        if (v.is_table())
        {
            continue;
        }
        AppendKey(out, k.str());
        out.append(" = ");
        AppendInlineValue(out, v, quotes);
        out.push_back('\n');
    }
    for (const auto& [k, v] : tbl)
    {
        const auto* child = v.as_table();
        if (child == nullptr)
        {
            continue;
        }
        std::string child_prefix;
        if (!prefix.empty())
        {
            child_prefix.append(prefix);
            child_prefix.push_back('.');
        }
        AppendKey(child_prefix, k.str());
        AppendTableSection(out, *child, child_prefix, quotes);
    }
}

inline void AppendJsonIndent(std::string& out, int depth)
{
    constexpr int kIndentSpaces = 4;
    out.append(static_cast<std::size_t>(depth * kIndentSpaces), ' ');
}

inline void AppendJsonNode(std::string& out, const ::toml::node& node, int depth);

inline void AppendJsonArray(std::string& out, const ::toml::array& arr, int depth)
{
    if (arr.empty())
    {
        out.append("[]");
        return;
    }
    out.append("[\n");
    for (std::size_t i = 0U; i < arr.size(); ++i)
    {
        AppendJsonIndent(out, depth + 1);
        AppendJsonNode(out, arr[i], depth + 1);
        if (i + 1U < arr.size())
        {
            out.push_back(',');
        }
        out.push_back('\n');
    }
    AppendJsonIndent(out, depth);
    out.push_back(']');
}

inline void AppendJsonTable(std::string& out, const ::toml::table& tbl, int depth)
{
    if (tbl.empty())
    {
        out.append("{}");
        return;
    }
    out.append("{\n");
    std::size_t idx = 0U;
    const std::size_t total = tbl.size();
    for (const auto& [k, v] : tbl)
    {
        AppendJsonIndent(out, depth + 1);
        out.push_back('"');
        core::json::AppendEscaped(out, k.str());
        out.append("\": ");
        AppendJsonNode(out, v, depth + 1);
        if (++idx < total)
        {
            out.push_back(',');
        }
        out.push_back('\n');
    }
    AppendJsonIndent(out, depth);
    out.push_back('}');
}

inline void AppendJsonNode(std::string& out, const ::toml::node& node, int depth)
{
    if (AppendScalarValue(out, node, true, StringQuoteStyle::Basic))
    {
        return;
    }
    if (const auto* a = node.as_array())
    {
        AppendJsonArray(out, *a, depth);
    }
    else if (const auto* t = node.as_table())
    {
        AppendJsonTable(out, *t, depth);
    }
    else
    {
        out.append("null");
    }
}

} // namespace detail

inline void AppendArray(std::string& out, const ::toml::array& arr,
                        StringQuoteStyle quotes = StringQuoteStyle::Basic)
{
    detail::AppendArrayImpl(out, arr, quotes);
}

[[nodiscard]] inline std::string SerializeTable(const ::toml::table& root,
                                                StringQuoteStyle quotes = StringQuoteStyle::Basic)
{
    std::string out;
    out.reserve(detail::kDefaultTableReserve);
    detail::AppendTableSection(out, root, {}, quotes);
    if (out.empty() || out.back() != '\n')
    {
        out.push_back('\n');
    }
    return out;
}

[[nodiscard]] inline std::string SerializeTableJson(const ::toml::table& root)
{
    std::string out;
    out.reserve(detail::kDefaultJsonReserve);
    detail::AppendJsonTable(out, root, 0);
    out.push_back('\n');
    return out;
}

} // namespace core::toml
