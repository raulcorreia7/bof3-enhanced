#include "engine/modding/script/vm_codec.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <lua.h>
#include <lualib.h>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace modding
{
namespace
{

constexpr std::uint64_t kRngStep = 0x9E3779B97F4A7C15ULL;
constexpr std::uint64_t kRngMulA = 0xBF58476D1CE4E5B9ULL;
constexpr std::uint64_t kRngMulB = 0x94D049BB133111EBULL;
constexpr unsigned kRngShiftA = 30U;
constexpr unsigned kRngShiftB = 27U;
constexpr unsigned kRngShiftC = 31U;
constexpr std::uint64_t kFnvOffset = 0xCBF29CE484222325ULL;
constexpr std::uint64_t kFnvPrime = 0x100000001B3ULL;
constexpr int kXoshiroRotA = 23;
constexpr unsigned kXoshiroShiftB = 17U;
constexpr int kXoshiroRotC = 45;
constexpr std::size_t kMaxCustomEventLen = 128U;
constexpr std::size_t kMaxCustomKeys = 256U;
constexpr int kMaxEncodeDepth = 16;
constexpr int kCodecThirdArgIdx = 3;

bool EncodeValueInner(lua_State* state, int index, std::string& out, std::size_t max_bytes,
                      int depth, std::set<const void*>& visiting);

bool AppendChecked(std::string& out, std::string_view chunk, std::size_t max_bytes)
{
    if (chunk.size() > max_bytes || out.size() > max_bytes - chunk.size())
    {
        return false;
    }
    out.append(chunk);
    return true;
}

constexpr std::size_t kTableEncodeOverhead = 16U;
constexpr std::size_t kDecimalBase = 10U;
constexpr std::size_t kMaxTableCount = 65536U;

bool EncodeTableEntry(lua_State* state, std::string& key_enc, std::string& val_enc,
                      std::size_t max_bytes, std::size_t& total, int depth,
                      std::set<const void*>& visiting)
{
    const int key_abs = lua_gettop(state) - 1;
    const int val_abs = lua_gettop(state);
    if (!EncodeValueInner(state, key_abs, key_enc, max_bytes, depth + 1, visiting) ||
        !EncodeValueInner(state, val_abs, val_enc, max_bytes, depth + 1, visiting))
    {
        return false;
    }
    if (key_enc.size() + val_enc.size() > max_bytes ||
        total > max_bytes - (key_enc.size() + val_enc.size()))
    {
        return false;
    }
    total += key_enc.size() + val_enc.size();
    return true;
}

bool AppendEncodedEntries(std::string& out,
                          const std::vector<std::pair<std::string, std::string>>& entries,
                          std::size_t max_bytes)
{
    if (!AppendChecked(out, std::format("T{}:", entries.size()), max_bytes))
    {
        return false;
    }
    for (const auto& [k, v] : entries)
    {
        if (!AppendChecked(out, k, max_bytes) || !AppendChecked(out, v, max_bytes))
        {
            return false;
        }
    }
    return true;
}

bool EncodeTableInner(lua_State* state, int abs_idx, std::string& out, std::size_t max_bytes,
                      int depth, std::set<const void*>& visiting)
{
    if (depth >= kMaxEncodeDepth)
    {
        return false;
    }
    const void* ptr = lua_topointer(state, abs_idx);
    if (!visiting.insert(ptr).second)
    {
        return false;
    }
    std::vector<std::pair<std::string, std::string>> entries;
    lua_pushnil(state);
    std::size_t total = out.size() + kTableEncodeOverhead;
    while (lua_next(state, abs_idx) != 0)
    {
        std::string key_enc;
        std::string val_enc;
        if (!EncodeTableEntry(state, key_enc, val_enc, max_bytes, total, depth, visiting))
        {
            lua_pop(state, 2);
            visiting.erase(ptr);
            return false;
        }
        entries.emplace_back(std::move(key_enc), std::move(val_enc));
        lua_pop(state, 1);
    }
    visiting.erase(ptr);
    std::ranges::sort(entries);
    return AppendEncodedEntries(out, entries, max_bytes);
}

bool EncodeValueInner(lua_State* state, int index, std::string& out, std::size_t max_bytes,
                      int depth, std::set<const void*>& visiting)
{
    const int abs_idx = index > 0 ? index : (lua_gettop(state) + index + 1);
    const int kind = lua_type(state, abs_idx);
    if (kind == LUA_TNIL || kind == LUA_TNONE)
    {
        return AppendChecked(out, "z", max_bytes);
    }
    if (kind == LUA_TBOOLEAN)
    {
        return AppendChecked(out, lua_toboolean(state, abs_idx) != 0 ? "b1" : "b0", max_bytes);
    }
    if (kind == LUA_TNUMBER)
    {
        const double num = lua_tonumber(state, abs_idx);
        if (!std::isfinite(num))
        {
            return false;
        }
        const std::string body = std::format("{:.17g}", num);
        return AppendChecked(out, std::format("n{}:{}", body.size(), body), max_bytes);
    }
    if (kind == LUA_TSTRING)
    {
        std::size_t len = 0;
        const char* data = lua_tolstring(state, abs_idx, &len);
        const std::string header = std::format("s{}:", len);
        return AppendChecked(out, header, max_bytes) &&
               AppendChecked(out, std::string_view(data, len), max_bytes);
    }
    if (kind == LUA_TTABLE)
    {
        return EncodeTableInner(state, abs_idx, out, max_bytes, depth, visiting);
    }
    return false;
}

bool ParseFiniteDouble(std::string_view text, double& out) noexcept
{
    if (text.empty())
    {
        return false;
    }
    double val = 0.0;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L &&                                \
    (!defined(_LIBCPP_VERSION) || _LIBCPP_VERSION >= 200000)
    const char* const begin = text.data();
    const char* const end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, val);
    if (ec != std::errc{} || ptr != end || !std::isfinite(val))
    {
        return false;
    }
#else
    const char first = text.front();
    if (first == ' ' || (first >= '\t' && first <= '\r') || first == '+')
    {
        return false;
    }
    const std::size_t sign_offset = (first == '-') ? 1U : 0U;
    if (text.size() >= sign_offset + 2U && text[sign_offset] == '0' &&
        (text[sign_offset + 1U] == 'x' || text[sign_offset + 1U] == 'X'))
    {
        return false;
    }
    constexpr std::size_t kStackBufSize = 256U;
    if (text.size() >= kStackBufSize)
    {
        return false;
    }
    std::array<char, kStackBufSize> buf{};
    std::memcpy(buf.data(), text.data(), text.size());
    buf[text.size()] = '\0';
    errno = 0;
    char* end = nullptr;
    val = std::strtod(buf.data(), &end);
    if (errno == ERANGE || end != buf.data() + text.size() || !std::isfinite(val))
    {
        return false;
    }
#endif
    out = val;
    return true;
}

bool ParseLengthHeader(std::string_view& rest, std::size_t& out_len) noexcept
{
    const std::size_t colon = rest.find(':');
    if (colon == std::string_view::npos || colon == 0U)
    {
        return false;
    }
    std::size_t len = 0U;
    for (std::size_t i = 0; i < colon; ++i)
    {
        const char ch = rest[i];
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        const auto digit = static_cast<std::size_t>(ch - '0');
        if (len > (SIZE_MAX - digit) / kDecimalBase)
        {
            return false;
        }
        len = (len * kDecimalBase) + digit;
    }
    rest.remove_prefix(colon + 1U);
    out_len = len;
    return true;
}

bool DecodeValueInner(lua_State* state, std::string_view& rest, int depth);

bool DecodeBoolPayload(lua_State* state, std::string_view& rest)
{
    if (rest.empty() || (rest.front() != '0' && rest.front() != '1'))
    {
        return false;
    }
    lua_pushboolean(state, rest.front() == '1' ? 1 : 0);
    rest.remove_prefix(1U);
    return true;
}

bool DecodeTableInner(lua_State* state, std::string_view& rest, std::size_t len, int depth)
{
    if (len > kMaxTableCount)
    {
        return false;
    }
    lua_newtable(state);
    for (std::size_t i = 0; i < len; ++i)
    {
        if (!DecodeValueInner(state, rest, depth + 1))
        {
            lua_pop(state, 1);
            return false;
        }
        if (!DecodeValueInner(state, rest, depth + 1))
        {
            lua_pop(state, 2);
            return false;
        }
        lua_rawset(state, -kCodecThirdArgIdx);
    }
    return true;
}

bool DecodeScalarPayload(lua_State* state, char tag, std::string_view& rest, std::size_t len)
{
    if (rest.size() < len)
    {
        return false;
    }
    const std::string_view chunk = rest.substr(0, len);
    rest.remove_prefix(len);
    if (tag == 's')
    {
        lua_pushlstring(state, chunk.data(), chunk.size());
        return true;
    }
    double val = 0.0;
    if (!ParseFiniteDouble(chunk, val))
    {
        return false;
    }
    lua_pushnumber(state, val);
    return true;
}

bool DecodeValueInner(lua_State* state, std::string_view& rest, int depth)
{
    if (rest.empty() || depth > kMaxEncodeDepth)
    {
        return false;
    }
    const char tag = rest.front();
    rest.remove_prefix(1U);
    if (tag == 'z')
    {
        lua_pushnil(state);
        return true;
    }
    if (tag == 'b')
    {
        return DecodeBoolPayload(state, rest);
    }
    std::size_t len = 0U;
    if (!ParseLengthHeader(rest, len))
    {
        return false;
    }
    if (tag == 's' || tag == 'n')
    {
        return DecodeScalarPayload(state, tag, rest, len);
    }
    if (tag == 'T')
    {
        return DecodeTableInner(state, rest, len, depth);
    }
    return false;
}

std::optional<std::string> EncodeScalar(lua_State* state, int index, std::size_t max_bytes)
{
    const int kind = lua_type(state, index);
    if (kind == LUA_TNIL || kind == LUA_TNONE)
    {
        return std::string("z:");
    }
    if (kind == LUA_TBOOLEAN)
    {
        return lua_toboolean(state, index) != 0 ? "b:1" : "b:0";
    }
    if (kind == LUA_TNUMBER)
    {
        const double num = lua_tonumber(state, index);
        if (!std::isfinite(num))
        {
            return std::nullopt;
        }
        return std::format("n:{:.17g}", num);
    }
    if (kind == LUA_TSTRING)
    {
        std::size_t len = 0;
        const char* data = lua_tolstring(state, index, &len);
        std::string encoded = "s:" + EscapeToken({data, len});
        return encoded.size() <= max_bytes ? std::optional(std::move(encoded)) : std::nullopt;
    }
    return std::nullopt;
}

bool AppendCustomTableEntry(lua_State* state, std::vector<std::pair<std::string, std::string>>& out,
                            std::size_t& bytes, std::size_t max_bytes)
{
    if (out.size() >= kMaxCustomKeys || lua_type(state, -2) != LUA_TSTRING)
    {
        return false;
    }
    std::size_t key_len = 0;
    const char* key_ptr = lua_tolstring(state, -2, &key_len);
    std::string key = EscapeToken({key_ptr, key_len});
    const auto val = EncodeScalar(state, -1, max_bytes);
    if (!val || key.size() + val->size() + 2U > max_bytes - bytes)
    {
        return false;
    }
    bytes += key.size() + val->size() + 2U;
    out.emplace_back(std::move(key), *val);
    return true;
}

bool PushDecodedScalar(lua_State* state, std::string_view token)
{
    if (token.empty() || token == "z:")
    {
        lua_pushnil(state);
        return true;
    }
    if (token == "b:1" || token == "b:0")
    {
        lua_pushboolean(state, token.back() == '1' ? 1 : 0);
        return true;
    }
    if (token.starts_with("s:"))
    {
        const std::string text = UnescapeToken(token.substr(2));
        lua_pushlstring(state, text.data(), text.size());
        return true;
    }
    if (!token.starts_with("n:"))
    {
        return false;
    }
    double val = 0.0;
    if (!ParseFiniteDouble(token.substr(2), val))
    {
        return false;
    }
    lua_pushnumber(state, val);
    return true;
}

std::size_t FindUnescapedEquals(std::string_view line) noexcept
{
    std::size_t eq = 0U;
    while (eq < line.size() && line[eq] != '=')
    {
        eq += line[eq] == '\\' ? 2U : 1U;
    }
    return eq;
}

void DecodeCustomTableLine(lua_State* state, std::string_view line, std::size_t& count)
{
    const std::size_t eq = FindUnescapedEquals(line);
    if (eq >= line.size())
    {
        return;
    }
    const std::string key = UnescapeToken(line.substr(0, eq));
    lua_pushlstring(state, key.data(), key.size());
    if (!PushDecodedScalar(state, line.substr(eq + 1U)))
    {
        lua_pushnil(state);
    }
    lua_rawset(state, -kCodecThirdArgIdx);
    ++count;
}

std::optional<std::string> EncodeStorageValue(lua_State* state, std::size_t max_bytes)
{
    const int value_type = lua_type(state, -1);
    if (value_type == LUA_TBOOLEAN)
    {
        return lua_toboolean(state, -1) != 0 ? "b:1" : "b:0";
    }
    if (value_type == LUA_TNUMBER)
    {
        return std::format("n:{:.17g}", lua_tonumber(state, -1));
    }
    if (value_type == LUA_TSTRING)
    {
        std::size_t len = 0;
        const char* data = lua_tolstring(state, -1, &len);
        return "s:" + EscapeToken({data, len});
    }
    if (value_type == LUA_TTABLE)
    {
        std::string encoded = "v:";
        std::set<const void*> visiting;
        if (!EncodeValueInner(state, -1, encoded, max_bytes, 0, visiting))
        {
            return std::nullopt;
        }
        return encoded;
    }
    return std::nullopt;
}

bool AppendStorageEntry(lua_State* thread, std::size_t max_entries, std::size_t& remaining,
                        std::vector<std::pair<std::string, std::string>>& entries)
{
    if (lua_type(thread, -2) != LUA_TSTRING)
    {
        return true;
    }
    const int key_len = lua_objlen(thread, -2);
    if (key_len < 0)
    {
        return false;
    }
    const auto ksize = static_cast<std::size_t>(key_len);
    if (entries.size() >= max_entries || ksize > remaining)
    {
        return false;
    }
    if (auto encoded = EncodeStorageValue(thread, remaining - ksize + 2U); encoded)
    {
        const std::size_t val_cost =
            lua_type(thread, -1) == LUA_TTABLE
                ? encoded->size() - 2U
                : static_cast<std::size_t>(std::max(0, lua_objlen(thread, -1)));
        if (ksize + val_cost > remaining)
        {
            return false;
        }
        remaining -= ksize + val_cost;
        std::size_t len = 0;
        const char* key = lua_tolstring(thread, -2, &len);
        entries.emplace_back(std::string(key, len), std::move(*encoded));
    }
    return true;
}

bool ParseStorageLine(std::string_view line, StorageLine& out)
{
    const std::size_t eq = FindUnescapedEquals(line);
    if (eq >= line.size())
    {
        return false;
    }
    out.key = UnescapeToken(line.substr(0, eq));
    const auto typed = line.substr(eq + 1U);
    if (typed == "b:1" || typed == "b:0")
    {
        out.value = typed.back() == '1';
        return true;
    }
    if (typed.starts_with("s:"))
    {
        out.value = UnescapeToken(typed.substr(2));
        return true;
    }
    if (typed.starts_with("v:"))
    {
        out.value = EncodedValue{std::string(typed.substr(2))};
        return true;
    }
    if (!typed.starts_with("n:"))
    {
        return false;
    }
    double value = 0.0;
    if (!ParseFiniteDouble(typed.substr(2), value))
    {
        return false;
    }
    out.value = value;
    return true;
}

}

std::uint64_t NextRng(std::uint64_t& state) noexcept
{
    state += kRngStep;
    std::uint64_t z = state;
    z = (z ^ (z >> kRngShiftA)) * kRngMulA;
    z = (z ^ (z >> kRngShiftB)) * kRngMulB;
    return z ^ (z >> kRngShiftC);
}

Xoshiro256PlusPlus Xoshiro256PlusPlus::Seed(std::uint64_t base_seed,
                                            std::string_view domain) noexcept
{
    std::uint64_t hash = kFnvOffset ^ base_seed;
    for (const char ch : domain)
    {
        hash ^= static_cast<std::uint8_t>(ch);
        hash *= kFnvPrime;
    }
    Xoshiro256PlusPlus rng{};
    for (std::uint64_t& word : rng.state)
    {
        word = NextRng(hash);
    }
    return rng;
}

std::uint64_t Xoshiro256PlusPlus::Next() noexcept
{
    auto& [s0, s1, s2, s3] = state;
    const std::uint64_t result = std::rotl(s0 + s3, kXoshiroRotA) + s0;
    const std::uint64_t shifted = s1 << kXoshiroShiftB;
    s2 ^= s0;
    s3 ^= s1;
    s1 ^= s2;
    s0 ^= s3;
    s2 ^= shifted;
    s3 = std::rotl(s3, kXoshiroRotC);
    return result;
}

std::string EscapeToken(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        if (ch == '\\' || ch == '\n' || ch == '=' || ch == '\0')
        {
            out.push_back('\\');
            const char token = ch == '\0' ? '0' : ch;
            out.push_back(ch == '\n' ? 'n' : token);
        }
        else
        {
            out.push_back(ch);
        }
    }
    return out;
}

std::string UnescapeToken(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        if (input[i] == '\\' && i + 1 < input.size())
        {
            const char next = input[++i];
            const char token = next == '0' ? '\0' : next;
            out.push_back(next == 'n' ? '\n' : token);
        }
        else
        {
            out.push_back(input[i]);
        }
    }
    return out;
}

bool EncodeValue(lua_State* state, int index, std::string& out, std::size_t max_bytes)
{
    out.clear();
    std::set<const void*> visiting;
    return EncodeValueInner(state, index, out, max_bytes, 0, visiting);
}

bool DecodeValue(lua_State* state, std::string_view payload)
{
    std::string_view rest = payload;
    return DecodeValueInner(state, rest, 0) && rest.empty();
}

std::string FormatLuaTable(lua_State* state, int abs_idx)
{
    std::string out = "{";
    int count = 0;
    constexpr int kMaxPreview = 16;
    lua_pushnil(state);
    while (lua_next(state, abs_idx) != 0 && count < kMaxPreview)
    {
        if (count > 0)
        {
            out += ", ";
        }
        out += FormatLuaValue(state, -2);
        out += "=";
        out += FormatLuaValue(state, -1);
        lua_pop(state, 1);
        ++count;
    }
    if (count == kMaxPreview)
    {
        lua_pop(state, 1);
        out += ", ...";
    }
    out += "}";
    return out;
}

std::string FormatLuaValue(lua_State* state, int index)
{
    const int abs_idx = index > 0 ? index : (lua_gettop(state) + index + 1);
    const int kind = lua_type(state, abs_idx);
    if (kind == LUA_TNIL || kind == LUA_TNONE)
    {
        return "nil";
    }
    if (kind == LUA_TBOOLEAN)
    {
        return lua_toboolean(state, abs_idx) != 0 ? "true" : "false";
    }
    if (kind == LUA_TNUMBER)
    {
        return std::format("{:.17g}", lua_tonumber(state, abs_idx));
    }
    if (kind == LUA_TSTRING)
    {
        std::size_t len = 0;
        const char* data = lua_tolstring(state, abs_idx, &len);
        return {data, len};
    }
    if (kind == LUA_TTABLE)
    {
        return FormatLuaTable(state, abs_idx);
    }
    return lua_typename(state, kind);
}

bool IsValidCustomEvent(std::string_view name) noexcept
{
    if (name.empty() || name.size() > kMaxCustomEventLen)
    {
        return false;
    }
    return std::ranges::all_of(name,
                               [](char ch)
                               {
                                   const bool lower = ch >= 'a' && ch <= 'z';
                                   const bool digit = ch >= '0' && ch <= '9';
                                   return lower || digit || ch == '_' || ch == '.' || ch == ':' ||
                                          ch == '-';
                               });
}

std::string EncodeCustomPayload(lua_State* state, int index, std::size_t max_bytes)
{
    if (lua_type(state, index) != LUA_TTABLE)
    {
        if (auto scalar = EncodeScalar(state, index, max_bytes))
        {
            return *scalar;
        }
        luaL_error(state, "custom event payload must be nil, bool, finite number, string or table");
    }
    std::vector<std::pair<std::string, std::string>> rows;
    std::size_t bytes = 2U;
    bool flat_ok = true;
    lua_pushnil(state);
    while (lua_next(state, index) != 0)
    {
        if (!AppendCustomTableEntry(state, rows, bytes, max_bytes))
        {
            lua_pop(state, 2);
            flat_ok = false;
            break;
        }
        lua_pop(state, 1);
    }
    if (flat_ok)
    {
        std::ranges::sort(rows);
        std::string out = "t:";
        for (const auto& [k, v] : rows)
        {
            out.append(k);
            out.push_back('=');
            out.append(v);
            out.push_back('\n');
        }
        return out;
    }
    std::string nested = "v:";
    std::set<const void*> visiting;
    if (!EncodeValueInner(state, index, nested, max_bytes, 0, visiting))
    {
        luaL_error(state, "custom event table payload exceeds limits or contains cycles");
    }
    return nested;
}

void DecodeCustomPayload(lua_State* state, std::string_view payload)
{
    if (payload.starts_with("v:"))
    {
        if (!DecodeValue(state, payload.substr(2)))
        {
            lua_pushnil(state);
        }
        return;
    }
    if (!payload.starts_with("t:"))
    {
        if (!PushDecodedScalar(state, payload))
        {
            lua_pushlstring(state, payload.data(), payload.size());
        }
        return;
    }
    lua_newtable(state);
    std::string_view rest = payload.substr(2);
    std::size_t count = 0U;
    while (!rest.empty() && count < kMaxCustomKeys)
    {
        const std::string_view line = rest.substr(0, rest.find('\n'));
        rest.remove_prefix(std::min(line.size() + 1U, rest.size()));
        DecodeCustomTableLine(state, line, count);
    }
}

std::string SerializeStorageTable(lua_State* thread, int storage_ref, std::size_t max_entries,
                                  std::size_t max_bytes)
{
    std::size_t remaining = max_bytes;
    lua_getref(thread, storage_ref);
    std::vector<std::pair<std::string, std::string>> entries;
    lua_pushnil(thread);
    while (lua_next(thread, -2) != 0)
    {
        if (!AppendStorageEntry(thread, max_entries, remaining, entries))
        {
            lua_pop(thread, kCodecThirdArgIdx);
            return {};
        }
        lua_pop(thread, 1);
    }
    lua_pop(thread, 1);
    std::ranges::sort(entries);
    std::string out;
    for (const auto& [key, val] : entries)
    {
        out += EscapeToken(key) + "=" + val + "\n";
    }
    return out;
}

bool ParseStorageBlob(std::string_view encoded, std::vector<StorageLine>& entries,
                      std::size_t max_entries, std::size_t max_bytes)
{
    if (encoded.size() > max_bytes)
    {
        return false;
    }
    while (!encoded.empty())
    {
        const auto line = encoded.substr(0, encoded.find('\n'));
        if (!line.empty() &&
            (entries.size() >= max_entries || !ParseStorageLine(line, entries.emplace_back())))
        {
            return false;
        }
        encoded.remove_prefix(std::min(line.size() + 1U, encoded.size()));
    }
    return true;
}

void PushStorageValue(lua_State* state, const StorageValue& value)
{
    if (const auto* str = std::get_if<std::string>(&value))
    {
        lua_pushlstring(state, str->data(), str->size());
    }
    else if (const auto* enc = std::get_if<EncodedValue>(&value))
    {
        if (!DecodeValue(state, enc->payload))
        {
            lua_pushnil(state);
        }
    }
    else if (const auto* num = std::get_if<double>(&value))
    {
        lua_pushnumber(state, *num);
    }
    else
    {
        lua_pushboolean(state, std::get<bool>(value));
    }
}

}
