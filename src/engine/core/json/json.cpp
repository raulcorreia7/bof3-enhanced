#include "engine/core/json/json.h"

#include "engine/core/memory/raii.h"
#include "engine/core/text/strings.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <type_traits>
#include <yyjson.h>

namespace core::json
{

namespace
{

inline constexpr std::uint8_t kControlLimit = 0x20U;
inline constexpr std::uint8_t kNibbleShift = 4U;
inline constexpr std::uint8_t kNibbleMask = 0x0FU;
inline constexpr std::size_t kFloatBufSize = 64U;
inline constexpr std::string_view kHexDigits = "0123456789abcdef";

struct DocDeleter
{
    void operator()(yyjson_doc* doc) const noexcept { yyjson_doc_free(doc); }
};

struct MutDocDeleter
{
    void operator()(yyjson_mut_doc* doc) const noexcept { yyjson_mut_doc_free(doc); }
};

using UniqueDoc = core::memory::UniqueHandle<yyjson_doc, DocDeleter>;
using UniqueMutDoc = core::memory::UniqueHandle<yyjson_mut_doc, MutDocDeleter>;

void AppendControlEscape(std::string& out, std::uint8_t byte_val)
{
    out += "\\u00";
    out.push_back(kHexDigits[(byte_val >> kNibbleShift) & kNibbleMask]);
    out.push_back(kHexDigits[byte_val & kNibbleMask]);
}

void AppendEscapedChar(std::string& out, char c)
{
    switch (c)
    {
    case '"':
        out += "\\\"";
        return;
    case '\\':
        out += "\\\\";
        return;
    case '\b':
        out += "\\b";
        return;
    case '\f':
        out += "\\f";
        return;
    case '\n':
        out += "\\n";
        return;
    case '\r':
        out += "\\r";
        return;
    case '\t':
        out += "\\t";
        return;
    default:
    {
        const auto u = static_cast<std::uint8_t>(c);
        if (u < kControlLimit)
        {
            AppendControlEscape(out, u);
        }
        else
        {
            out.push_back(c);
        }
        return;
    }
    }
}

template <class FloatT> void AppendFloat(std::string& out, FloatT v)
{
    if (!std::isfinite(v))
    {
        out += "null";
        return;
    }
    std::array<char, kFloatBufSize> tmp{};
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L &&                                \
    (!defined(_LIBCPP_VERSION) || _LIBCPP_VERSION >= 200000)
    const auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(), v);
    if (ec == std::errc{})
    {
        out.append(tmp.data(), ptr);
    }
    else
    {
        out += "null";
    }
#else
    int written = 0;
    if constexpr (std::is_same_v<std::remove_cv_t<FloatT>, float>)
    {
        written = std::snprintf(tmp.data(), tmp.size(), "%.9g", static_cast<double>(v));
    }
    else
    {
        written = std::snprintf(tmp.data(), tmp.size(), "%.17g", static_cast<double>(v));
    }
    if (written > 0 && static_cast<std::size_t>(written) < tmp.size())
    {
        out.append(tmp.data(), static_cast<std::size_t>(written));
    }
    else
    {
        out += "null";
    }
#endif
}

[[nodiscard]] std::expected<Value, std::string> ConvertNode(yyjson_val* node, std::size_t depth)
{
    if (node == nullptr)
    {
        return std::unexpected("unexpected null JSON node");
    }
    if (depth > kMaxParseDepth)
    {
        return std::unexpected("JSON nesting depth exceeded");
    }

    switch (yyjson_get_type(node))
    {
    case YYJSON_TYPE_NULL:
        return Value{std::monostate{}};
    case YYJSON_TYPE_BOOL:
        return Value{yyjson_get_bool(node)};
    case YYJSON_TYPE_NUM:
        switch (yyjson_get_subtype(node))
        {
        case YYJSON_SUBTYPE_UINT:
            return Value{static_cast<std::uint64_t>(yyjson_get_uint(node))};
        case YYJSON_SUBTYPE_SINT:
            return Value{static_cast<std::int64_t>(yyjson_get_sint(node))};
        case YYJSON_SUBTYPE_REAL:
            return Value{yyjson_get_real(node)};
        default:
            return std::unexpected("unsupported JSON number subtype");
        }
    case YYJSON_TYPE_STR:
    {
        const char* str = yyjson_get_str(node);
        const std::size_t len = yyjson_get_len(node);
        return Value{std::string(str != nullptr ? str : "", len)};
    }
    case YYJSON_TYPE_ARR:
    {
        Value::Array arr;
        arr.reserve(yyjson_arr_size(node));
        yyjson_arr_iter iter = yyjson_arr_iter_with(node);
        while (yyjson_val* elem = yyjson_arr_iter_next(&iter))
        {
            auto converted = ConvertNode(elem, depth + 1U);
            if (!converted)
            {
                return std::unexpected(std::move(converted.error()));
            }
            arr.push_back(std::move(*converted));
        }
        return Value{std::move(arr)};
    }
    case YYJSON_TYPE_OBJ:
    {
        Value::Object obj;
        obj.reserve(yyjson_obj_size(node));
        yyjson_obj_iter iter = yyjson_obj_iter_with(node);
        while (yyjson_val* key = yyjson_obj_iter_next(&iter))
        {
            yyjson_val* val = yyjson_obj_iter_get_val(key);
            auto converted = ConvertNode(val, depth + 1U);
            if (!converted)
            {
                return std::unexpected(std::move(converted.error()));
            }
            const char* key_str = yyjson_get_str(key);
            const std::size_t key_len = yyjson_get_len(key);
            obj.emplace_back(std::string(key_str != nullptr ? key_str : "", key_len),
                             std::move(*converted));
        }
        return Value{std::move(obj)};
    }
    default:
        return std::unexpected("unsupported JSON value type");
    }
}

[[nodiscard]] yyjson_mut_val* BuildMutNode(yyjson_mut_doc* doc, const Value& value)
{
    if (value.IsNull())
    {
        return yyjson_mut_null(doc);
    }
    if (const auto* b = std::get_if<bool>(&value.data))
    {
        return yyjson_mut_bool(doc, *b);
    }
    if (const auto* i = std::get_if<std::int64_t>(&value.data))
    {
        return yyjson_mut_sint(doc, *i);
    }
    if (const auto* u = std::get_if<std::uint64_t>(&value.data))
    {
        return yyjson_mut_uint(doc, *u);
    }
    if (const auto* d = std::get_if<double>(&value.data))
    {
        return std::isfinite(*d) ? yyjson_mut_real(doc, *d) : yyjson_mut_null(doc);
    }
    if (const auto* s = std::get_if<std::string>(&value.data))
    {
        return yyjson_mut_strn(doc, s->data(), s->size());
    }
    if (const auto* arr = std::get_if<Value::Array>(&value.data))
    {
        yyjson_mut_val* out = yyjson_mut_arr(doc);
        if (out == nullptr)
        {
            return nullptr;
        }
        for (const Value& elem : *arr)
        {
            yyjson_mut_val* child = BuildMutNode(doc, elem);
            if (child == nullptr || !yyjson_mut_arr_append(out, child))
            {
                return nullptr;
            }
        }
        return out;
    }
    if (const auto* obj = std::get_if<Value::Object>(&value.data))
    {
        yyjson_mut_val* out = yyjson_mut_obj(doc);
        if (out == nullptr)
        {
            return nullptr;
        }
        for (const auto& [k, v] : *obj)
        {
            yyjson_mut_val* key = yyjson_mut_strn(doc, k.data(), k.size());
            yyjson_mut_val* child = BuildMutNode(doc, v);
            if (key == nullptr || child == nullptr || !yyjson_mut_obj_add(out, key, child))
            {
                return nullptr;
            }
        }
        return out;
    }
    return yyjson_mut_null(doc);
}

} // namespace

void AppendEscaped(std::string& out, std::string_view text)
{
    out.reserve(out.size() + text.size());
    for (const char c : text)
    {
        AppendEscapedChar(out, c);
    }
}

std::string Escape(std::string_view text)
{
    std::string out;
    AppendEscaped(out, text);
    return out;
}

Writer::Writer(std::size_t reserve_bytes)
{
    m_buf.reserve(reserve_bytes);
}

void Writer::BeginValue()
{
    if (m_scopes.empty())
    {
        return;
    }
    Scope& top = m_scopes.back();
    if (top.kind == ScopeKind::Object)
    {
        top.expecting_value = false;
        ++top.count;
        return;
    }
    if (top.count > 0U)
    {
        m_buf.push_back(',');
    }
    ++top.count;
}

Writer& Writer::BeginObject()
{
    BeginValue();
    m_buf.push_back('{');
    m_scopes.push_back(Scope{ScopeKind::Object, 0U, false});
    return *this;
}

Writer& Writer::EndObject()
{
    m_buf.push_back('}');
    if (!m_scopes.empty() && m_scopes.back().kind == ScopeKind::Object)
    {
        m_scopes.pop_back();
    }
    return *this;
}

Writer& Writer::BeginArray()
{
    BeginValue();
    m_buf.push_back('[');
    m_scopes.push_back(Scope{ScopeKind::Array, 0U, false});
    return *this;
}

Writer& Writer::EndArray()
{
    m_buf.push_back(']');
    if (!m_scopes.empty() && m_scopes.back().kind == ScopeKind::Array)
    {
        m_scopes.pop_back();
    }
    return *this;
}

Writer& Writer::Key(std::string_view name)
{
    if (!m_scopes.empty() && m_scopes.back().kind == ScopeKind::Object)
    {
        Scope& top = m_scopes.back();
        if (top.count > 0U)
        {
            m_buf.push_back(',');
        }
        top.expecting_value = true;
    }
    m_buf.push_back('"');
    AppendEscaped(m_buf, name);
    m_buf += "\":";
    return *this;
}

Writer& Writer::NullValue()
{
    BeginValue();
    m_buf += "null";
    return *this;
}

Writer& Writer::Value(bool v)
{
    BeginValue();
    m_buf += v ? "true" : "false";
    return *this;
}

Writer& Writer::Value(std::int32_t v)
{
    return Value(static_cast<std::int64_t>(v));
}

Writer& Writer::Value(std::int64_t v)
{
    BeginValue();
    core::string::AppendInt(m_buf, v);
    return *this;
}

Writer& Writer::Value(std::uint32_t v)
{
    return Value(static_cast<std::uint64_t>(v));
}

Writer& Writer::Value(std::uint64_t v)
{
    BeginValue();
    core::string::AppendInt(m_buf, v);
    return *this;
}

Writer& Writer::Value(float v)
{
    BeginValue();
    AppendFloat(m_buf, v);
    return *this;
}

Writer& Writer::Value(double v)
{
    BeginValue();
    AppendFloat(m_buf, v);
    return *this;
}

Writer& Writer::Value(std::string_view v)
{
    BeginValue();
    m_buf.push_back('"');
    AppendEscaped(m_buf, v);
    m_buf.push_back('"');
    return *this;
}

Writer& Writer::Value(const char* v)
{
    if (v == nullptr)
    {
        return NullValue();
    }
    return Value(std::string_view{v});
}

Writer& Writer::RawJson(std::string_view fragment)
{
    BeginValue();
    m_buf.append(fragment);
    return *this;
}

std::string Writer::Take()
{
    m_scopes.clear();
    return std::move(m_buf);
}

void Writer::Clear() noexcept
{
    m_buf.clear();
    m_scopes.clear();
}

bool Value::IsNumber() const noexcept
{
    return std::holds_alternative<std::int64_t>(data) ||
           std::holds_alternative<std::uint64_t>(data) || std::holds_alternative<double>(data);
}

std::optional<bool> Value::AsBool() const noexcept
{
    if (const auto* b = std::get_if<bool>(&data))
    {
        return *b;
    }
    return std::nullopt;
}

std::optional<std::int64_t> Value::AsI64() const noexcept
{
    if (const auto* i = std::get_if<std::int64_t>(&data))
    {
        return *i;
    }
    if (const auto* u = std::get_if<std::uint64_t>(&data))
    {
        if (*u <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        {
            return static_cast<std::int64_t>(*u);
        }
    }
    return std::nullopt;
}

std::optional<std::uint64_t> Value::AsU64() const noexcept
{
    if (const auto* u = std::get_if<std::uint64_t>(&data))
    {
        return *u;
    }
    if (const auto* i = std::get_if<std::int64_t>(&data))
    {
        if (*i >= 0)
        {
            return static_cast<std::uint64_t>(*i);
        }
    }
    return std::nullopt;
}

std::optional<double> Value::AsF64() const noexcept
{
    if (const auto* d = std::get_if<double>(&data))
    {
        return *d;
    }
    if (const auto* i = std::get_if<std::int64_t>(&data))
    {
        return static_cast<double>(*i);
    }
    if (const auto* u = std::get_if<std::uint64_t>(&data))
    {
        return static_cast<double>(*u);
    }
    return std::nullopt;
}

std::optional<std::string_view> Value::AsString() const noexcept
{
    if (const auto* s = std::get_if<std::string>(&data))
    {
        return std::string_view{*s};
    }
    return std::nullopt;
}

const Value::Array* Value::AsArray() const noexcept
{
    return std::get_if<Array>(&data);
}

const Value::Object* Value::AsObject() const noexcept
{
    return std::get_if<Object>(&data);
}

const Value* Value::Find(std::string_view key) const noexcept
{
    const auto* obj = AsObject();
    if (obj == nullptr)
    {
        return nullptr;
    }
    for (const auto& [k, v] : *obj)
    {
        if (k == key)
        {
            return &v;
        }
    }
    return nullptr;
}

std::expected<Value, std::string> Parse(std::string_view text)
{
    if (text.empty())
    {
        return std::unexpected("empty JSON input");
    }
    yyjson_read_err err{};
    UniqueDoc doc(yyjson_read_opts(const_cast<char*>(text.data()), text.size(), 0, nullptr, &err));
    if (!doc)
    {
        return std::unexpected(err.msg != nullptr ? std::string(err.msg) : "invalid JSON");
    }
    return ConvertNode(yyjson_doc_get_root(doc.get()), 0U);
}

std::string Serialize(const Value& value, bool pretty)
{
    UniqueMutDoc doc(yyjson_mut_doc_new(nullptr));
    if (!doc)
    {
        return {};
    }
    yyjson_mut_val* root = BuildMutNode(doc.get(), value);
    if (root == nullptr)
    {
        return {};
    }
    yyjson_mut_doc_set_root(doc.get(), root);
    std::size_t len = 0U;
    const yyjson_write_flag flags = pretty ? YYJSON_WRITE_PRETTY_TWO_SPACES : 0U;
    core::memory::UniqueMalloc<char> raw(
        yyjson_mut_write_opts(doc.get(), flags, nullptr, &len, nullptr));
    if (!raw)
    {
        return {};
    }
    return std::string(raw.get(), len);
}

} // namespace core::json
