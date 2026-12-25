#pragma once

// Shared RFC 8259 JSON writer and non-throwing DOM parser API.
// Third-party parser headers stay strictly inside json.cpp.

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace core::json
{

inline constexpr std::size_t kDefaultReserveBytes = 256U;
inline constexpr std::size_t kMaxParseDepth = 128U;

[[nodiscard]] std::string Escape(std::string_view text);
void AppendEscaped(std::string& out, std::string_view text);

class Writer
{
public:
    explicit Writer(std::size_t reserve_bytes = kDefaultReserveBytes);

    Writer& BeginObject();
    Writer& EndObject();
    Writer& BeginArray();
    Writer& EndArray();

    Writer& Key(std::string_view name);
    Writer& NullValue();
    Writer& Value(bool v);
    Writer& Value(std::int32_t v);
    Writer& Value(std::int64_t v);
    Writer& Value(std::uint32_t v);
    Writer& Value(std::uint64_t v);
    Writer& Value(float v);
    Writer& Value(double v);
    Writer& Value(std::string_view v);
    Writer& Value(const char* v);
    Writer& RawJson(std::string_view fragment);

    template <std::same_as<std::size_t> SizeT>
        requires(!std::same_as<SizeT, std::uint64_t> && !std::same_as<SizeT, std::uint32_t>)
    Writer& Value(SizeT v)
    {
        return Value(static_cast<std::uint64_t>(v));
    }

    [[nodiscard]] std::string_view View() const noexcept { return m_buf; }

    [[nodiscard]] std::string Take();
    void Clear() noexcept;

private:
    enum class ScopeKind : std::uint8_t
    {
        Object,
        Array,
    };

    struct Scope
    {
        ScopeKind kind = ScopeKind::Object;
        std::size_t count = 0U;
        bool expecting_value = false;
    };

    void BeginValue();
    void AppendSigned(std::int64_t v);
    void AppendUnsigned(std::uint64_t v);

    std::string m_buf;
    std::vector<Scope> m_scopes;
};

struct Value
{
    using Array = std::vector<Value>;
    using Object = std::vector<std::pair<std::string, Value>>;
    using Storage = std::variant<std::monostate, bool, std::int64_t, std::uint64_t, double,
                                 std::string, Array, Object>;

    Storage data{};

    [[nodiscard]] bool IsNull() const noexcept
    {
        return std::holds_alternative<std::monostate>(data);
    }

    [[nodiscard]] bool IsBool() const noexcept { return std::holds_alternative<bool>(data); }

    [[nodiscard]] bool IsInt() const noexcept { return std::holds_alternative<std::int64_t>(data); }

    [[nodiscard]] bool IsUint() const noexcept
    {
        return std::holds_alternative<std::uint64_t>(data);
    }

    [[nodiscard]] bool IsNumber() const noexcept;

    [[nodiscard]] bool IsString() const noexcept
    {
        return std::holds_alternative<std::string>(data);
    }

    [[nodiscard]] bool IsArray() const noexcept { return std::holds_alternative<Array>(data); }

    [[nodiscard]] bool IsObject() const noexcept { return std::holds_alternative<Object>(data); }

    [[nodiscard]] std::optional<bool> AsBool() const noexcept;
    [[nodiscard]] std::optional<std::int64_t> AsI64() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> AsU64() const noexcept;
    [[nodiscard]] std::optional<double> AsF64() const noexcept;
    [[nodiscard]] std::optional<std::string_view> AsString() const noexcept;
    [[nodiscard]] const Array* AsArray() const noexcept;
    [[nodiscard]] const Object* AsObject() const noexcept;
    [[nodiscard]] const Value* Find(std::string_view key) const noexcept;
};

[[nodiscard]] std::expected<Value, std::string> Parse(std::string_view text);
[[nodiscard]] std::string Serialize(const Value& value, bool pretty = false);

} // namespace core::json
