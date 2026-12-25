#include "ui/toolkit/ui_state.h"

#include "base/math/math.h"
#include "base/memory/string_map.h"
#include "base/text/strings.h"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace ui
{
namespace
{

std::string_view StripQuotes(std::string_view s) noexcept
{
    if (s.size() >= 2U &&
        ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\'')))
    {
        return s.substr(1U, s.size() - 2U);
    }
    return s;
}

bool TryParseDouble(std::string_view s, double& out) noexcept
{
    if (s.empty())
    {
        return false;
    }
    const std::string copy(s);
    char* end = nullptr;
    const double val = std::strtod(copy.c_str(), &end);
    if (end == copy.c_str() || *end != '\0' || !std::isfinite(val))
    {
        return false;
    }
    out = val;
    return true;
}

bool IsNullKeyword(std::string_view rhs) noexcept
{
    return rhs == "null" || rhs == "none" || rhs.empty();
}

bool IntEqualsString(std::int64_t lhs, std::string_view rhs_unquoted) noexcept
{
    std::int64_t parsed = 0;
    const auto res =
        std::from_chars(rhs_unquoted.data(), rhs_unquoted.data() + rhs_unquoted.size(), parsed);
    if (res.ec == std::errc{} && res.ptr == rhs_unquoted.data() + rhs_unquoted.size())
    {
        return lhs == parsed;
    }
    double d = 0.0;
    return TryParseDouble(rhs_unquoted, d) && core::NearlyEqual(static_cast<double>(lhs), d);
}

bool ValuesEqual(const UIValue* lhs, std::string_view rhs_raw)
{
    const std::string_view rhs = core::TrimAscii(rhs_raw);
    const std::string_view rhs_unquoted = StripQuotes(rhs);
    const bool rhs_quoted = rhs_unquoted.size() != rhs.size();
    if (lhs == nullptr || std::holds_alternative<std::monostate>(*lhs))
    {
        return !rhs_quoted && IsNullKeyword(rhs);
    }
    if (const auto* b = std::get_if<bool>(lhs))
    {
        return (rhs == "true" && *b) || (rhs == "false" && !*b);
    }
    if (const auto* i = std::get_if<std::int64_t>(lhs))
    {
        return IntEqualsString(*i, rhs_unquoted);
    }
    if (const auto* d = std::get_if<double>(lhs))
    {
        double parsed = 0.0;
        return TryParseDouble(rhs_unquoted, parsed) && core::NearlyEqual(*d, parsed);
    }
    if (const auto* s = std::get_if<std::string>(lhs))
    {
        return *s == rhs_unquoted;
    }
    return FormatUIValue(*lhs) == rhs_unquoted;
}

std::size_t FindOutsideQuotes(std::string_view expr, std::string_view op) noexcept
{
    char quote = '\0';
    for (std::size_t i = 0U; i + op.size() <= expr.size(); ++i)
    {
        const char ch = expr[i];
        if (quote != '\0')
        {
            quote = (ch == quote) ? '\0' : quote;
            continue;
        }
        if (ch == '"' || ch == '\'')
        {
            quote = ch;
        }
        else if (expr.substr(i, op.size()) == op)
        {
            return i;
        }
    }
    return std::string_view::npos;
}

bool EvalAtom(const UIDataStore& store, std::string_view raw)
{
    std::string_view expr = core::TrimAscii(raw);
    if (expr.empty())
    {
        return false;
    }
    bool negate = false;
    while (!expr.empty() && expr.front() == '!')
    {
        negate = !negate;
        expr = core::TrimAscii(expr.substr(1U));
    }
    bool result = false;
    if (const std::size_t eq = FindOutsideQuotes(expr, "=="); eq != std::string_view::npos)
    {
        const std::string_view key = core::TrimAscii(expr.substr(0U, eq));
        const std::string_view rhs = core::TrimAscii(expr.substr(eq + 2U));
        result = ValuesEqual(store.Get(key), rhs);
    }
    else if (const std::size_t ne = FindOutsideQuotes(expr, "!="); ne != std::string_view::npos)
    {
        const std::string_view key = core::TrimAscii(expr.substr(0U, ne));
        const std::string_view rhs = core::TrimAscii(expr.substr(ne + 2U));
        result = !ValuesEqual(store.Get(key), rhs);
    }
    else if (expr == "true")
    {
        result = true;
    }
    else if (expr == "false")
    {
        result = false;
    }
    else
    {
        const UIValue* val = store.Get(expr);
        result = val != nullptr && UIValueTruthy(*val);
    }
    return negate ? !result : result;
}

bool EvalAnd(const UIDataStore& store, std::string_view expr)
{
    std::size_t pos = 0U;
    while (pos <= expr.size())
    {
        const std::string_view tail = expr.substr(pos);
        const std::size_t op = FindOutsideQuotes(tail, "&&");
        const std::string_view part = op == std::string_view::npos ? tail : tail.substr(0U, op);
        if (!EvalAtom(store, part))
        {
            return false;
        }
        if (op == std::string_view::npos)
        {
            break;
        }
        pos += op + 2U;
    }
    return true;
}

} // namespace

std::string_view ViewStateName(ViewState state) noexcept
{
    switch (state)
    {
    case ViewState::Idle:
        return "Idle";
    case ViewState::Loading:
        return "Loading";
    case ViewState::Ready:
        return "Ready";
    case ViewState::Empty:
        return "Empty";
    case ViewState::Error:
        return "Error";
    }
    return "Idle";
}

bool CanTransitionViewState(ViewState from, ViewState to) noexcept
{
    if (from == to)
    {
        return true;
    }
    switch (from)
    {
    case ViewState::Idle:
        return to == ViewState::Loading || to == ViewState::Ready || to == ViewState::Empty ||
               to == ViewState::Error;
    case ViewState::Loading:
    case ViewState::Ready:
    case ViewState::Empty:
        return true;
    case ViewState::Error:
        return to == ViewState::Loading || to == ViewState::Idle;
    }
    return false;
}

bool ViewStateMachine::TransitionTo(ViewState next, std::string_view err)
{
    if (!CanTransitionViewState(state, next))
    {
        return false;
    }
    if (state == next && (next != ViewState::Error || error_message == err))
    {
        return true;
    }
    state = next;
    if (next == ViewState::Error)
    {
        error_message.assign(err);
    }
    else
    {
        error_message.clear();
    }
    ++revision;
    return true;
}

void ViewStateMachine::Reset()
{
    state = ViewState::Idle;
    error_message.clear();
    ++revision;
}

std::string FormatUIValue(const UIValue& value)
{
    if (std::holds_alternative<std::monostate>(value))
    {
        return {};
    }
    if (const auto* b = std::get_if<bool>(&value))
    {
        return *b ? "true" : "false";
    }
    if (const auto* i = std::get_if<std::int64_t>(&value))
    {
        return std::format("{}", *i);
    }
    if (const auto* d = std::get_if<double>(&value))
    {
        if (std::fabs(*d - std::round(*d)) <= core::kEpsilon<double>)
        {
            return std::format("{:.0f}", *d);
        }
        return std::format("{:.2f}", *d);
    }
    if (const auto* s = std::get_if<std::string>(&value))
    {
        return *s;
    }
    const auto& list = std::get<std::vector<std::string>>(value);
    std::string out;
    for (std::size_t idx = 0U; idx < list.size(); ++idx)
    {
        if (idx > 0U)
        {
            out += ", ";
        }
        out += list[idx];
    }
    return out;
}

bool UIValueTruthy(const UIValue& value) noexcept
{
    if (std::holds_alternative<std::monostate>(value))
    {
        return false;
    }
    if (const auto* b = std::get_if<bool>(&value))
    {
        return *b;
    }
    if (const auto* i = std::get_if<std::int64_t>(&value))
    {
        return *i != 0;
    }
    if (const auto* d = std::get_if<double>(&value))
    {
        return std::isfinite(*d) && std::fabs(*d) > core::kEpsilon<double>;
    }
    if (const auto* s = std::get_if<std::string>(&value))
    {
        return !s->empty();
    }
    return !std::get<std::vector<std::string>>(value).empty();
}

struct UIDataStore::Impl
{
    core::memory::StringMap<UIValue> values;
    std::uint64_t revision = 1U;
};

UIDataStore::UIDataStore() noexcept = default;
UIDataStore::~UIDataStore() = default;
UIDataStore::UIDataStore(UIDataStore&&) noexcept = default;
UIDataStore& UIDataStore::operator=(UIDataStore&&) noexcept = default;

UIDataStore::Impl& UIDataStore::EnsureImpl()
{
    if (m_impl == nullptr)
    {
        m_impl = std::make_unique<Impl>();
    }
    return *m_impl;
}

std::uint64_t UIDataStore::Revision() const noexcept
{
    return m_impl != nullptr ? m_impl->revision : 1U;
}

std::size_t UIDataStore::Size() const noexcept
{
    return m_impl != nullptr ? m_impl->values.size() : 0U;
}

void UIDataStore::Set(std::string_view key, UIValue value)
{
    if (key.empty())
    {
        return;
    }
    Impl& impl = EnsureImpl();
    if (auto it = impl.values.find(key); it != impl.values.end())
    {
        if (it->second == value)
        {
            return;
        }
        it->second = std::move(value);
    }
    else
    {
        impl.values.emplace(std::string(key), std::move(value));
    }
    ++impl.revision;
}

void UIDataStore::SetBool(std::string_view key, bool value)
{
    Set(key, UIValue{value});
}

void UIDataStore::SetInt(std::string_view key, std::int64_t value)
{
    Set(key, UIValue{value});
}

void UIDataStore::SetDouble(std::string_view key, double value)
{
    Set(key, UIValue{value});
}

void UIDataStore::SetString(std::string_view key, std::string value)
{
    Set(key, UIValue{std::move(value)});
}

void UIDataStore::SetList(std::string_view key, std::vector<std::string> value)
{
    Set(key, UIValue{std::move(value)});
}

const UIValue* UIDataStore::Get(std::string_view key) const noexcept
{
    if (m_impl == nullptr)
    {
        return nullptr;
    }
    const auto it = m_impl->values.find(key);
    return it == m_impl->values.end() ? nullptr : &it->second;
}

std::string UIDataStore::GetString(std::string_view key, std::string_view fallback) const
{
    const UIValue* val = Get(key);
    if (val == nullptr || std::holds_alternative<std::monostate>(*val))
    {
        return std::string(fallback);
    }
    return FormatUIValue(*val);
}

bool UIDataStore::GetBool(std::string_view key, bool fallback) const noexcept
{
    const UIValue* val = Get(key);
    if (val == nullptr)
    {
        return fallback;
    }
    return UIValueTruthy(*val);
}

std::int64_t UIDataStore::GetInt(std::string_view key, std::int64_t fallback) const noexcept
{
    const UIValue* val = Get(key);
    if (val == nullptr)
    {
        return fallback;
    }
    if (const auto* i = std::get_if<std::int64_t>(val))
    {
        return *i;
    }
    if (const auto* d = std::get_if<double>(val))
    {
        return static_cast<std::int64_t>(*d);
    }
    if (const auto* b = std::get_if<bool>(val))
    {
        return *b ? 1 : 0;
    }
    return fallback;
}

double UIDataStore::GetDouble(std::string_view key, double fallback) const noexcept
{
    const UIValue* val = Get(key);
    if (val == nullptr)
    {
        return fallback;
    }
    if (const auto* d = std::get_if<double>(val))
    {
        return *d;
    }
    if (const auto* i = std::get_if<std::int64_t>(val))
    {
        return static_cast<double>(*i);
    }
    if (const auto* b = std::get_if<bool>(val))
    {
        return *b ? 1.0 : 0.0;
    }
    return fallback;
}

bool UIDataStore::Remove(std::string_view key)
{
    if (m_impl == nullptr)
    {
        return false;
    }
    const auto it = m_impl->values.find(key);
    if (it == m_impl->values.end())
    {
        return false;
    }
    m_impl->values.erase(it);
    ++m_impl->revision;
    return true;
}

void UIDataStore::Clear()
{
    if (m_impl == nullptr || m_impl->values.empty())
    {
        return;
    }
    m_impl->values.clear();
    ++m_impl->revision;
}

namespace
{
std::size_t TryAppendPlaceholder(const UIDataStore& store, std::string_view tmpl, std::size_t i,
                                 std::string& out)
{
    if (i + 1U >= tmpl.size())
    {
        return 0U;
    }
    if (tmpl[i + 1U] == '$')
    {
        out.push_back('$');
        return 2U;
    }
    if (tmpl[i + 1U] != '{')
    {
        return 0U;
    }
    const std::size_t close = tmpl.find('}', i + 2U);
    if (close == std::string_view::npos)
    {
        return 0U;
    }
    const std::string_view key = core::TrimAscii(tmpl.substr(i + 2U, close - (i + 2U)));
    if (const UIValue* val = store.Get(key); val != nullptr)
    {
        out += FormatUIValue(*val);
    }
    return (close + 1U) - i;
}
} // namespace

std::string UIDataStore::Interpolate(std::string_view tmpl) const
{
    if (tmpl.find('$') == std::string_view::npos)
    {
        return std::string(tmpl);
    }
    std::string out;
    out.reserve(tmpl.size());
    std::size_t i = 0U;
    while (i < tmpl.size())
    {
        if (tmpl[i] == '$')
        {
            if (const std::size_t consumed = TryAppendPlaceholder(*this, tmpl, i, out);
                consumed > 0U)
            {
                i += consumed;
                continue;
            }
        }
        out.push_back(tmpl[i++]);
    }
    return out;
}

bool UIDataStore::EvalCondition(std::string_view expr) const
{
    const std::string_view trimmed = core::TrimAscii(expr);
    if (trimmed.empty())
    {
        return true;
    }
    std::size_t pos = 0U;
    while (pos <= trimmed.size())
    {
        const std::string_view tail = trimmed.substr(pos);
        const std::size_t op = FindOutsideQuotes(tail, "||");
        const std::string_view part = op == std::string_view::npos ? tail : tail.substr(0U, op);
        if (EvalAnd(*this, part))
        {
            return true;
        }
        if (op == std::string_view::npos)
        {
            break;
        }
        pos += op + 2U;
    }
    return false;
}

} // namespace ui
