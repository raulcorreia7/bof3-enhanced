#include "game/save_codec.h"

#include "base/endian.h"
#include "base/strings.h"
#include "runtime/save_codec.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace bof3
{
namespace
{

constexpr std::size_t kAreaOffset = 0x224U;
constexpr std::size_t kZennyOffset = 0x878U;
constexpr std::size_t kLevelOffset = 0xEA8U;
constexpr std::size_t kTimeHourOffset = 0xEACU;
constexpr std::size_t kTimeMinOffset = 0xEADU;
constexpr std::size_t kTimeSecOffset = 0xEAEU;
constexpr std::size_t kExpOffset = 0xEB0U;
constexpr std::uint32_t kU16Mask = 0xFFFFU;
constexpr std::uint32_t kByteMask = 0xFFU;
constexpr std::string_view kDefaultSlotFilename = "BASLUS-00422BOF300";

struct SaveSlotFields
{
    int slot = 1;
    std::string filename;
    std::uint16_t checksum = 0;
    bool checksum_valid = false;
    std::optional<std::uint32_t> area;
    std::optional<std::uint32_t> zenny;
    std::optional<std::uint32_t> level;
    std::optional<std::uint32_t> exp;
    std::optional<std::uint32_t> play_time_hours;
    std::optional<std::uint32_t> play_time_minutes;
    std::optional<std::uint32_t> play_time_seconds;
    std::string raw_hex;
};

constexpr std::size_t kMinSaveBlockSize = kPayloadOffset + kPayloadLength;

SaveSlotFields ExtractFields(std::span<const std::uint8_t> block, int slot,
                             std::string_view filename)
{
    SaveSlotFields f{};
    f.slot = slot;
    f.filename = std::string(filename);
    f.raw_hex = core::HexEncode(block);
    if (block.size() < kMinSaveBlockSize)
    {
        return f;
    }
    f.checksum = core::ReadLe16(block.data() + kChecksumOffset);
    f.checksum_valid = VerifySaveChecksum(block);
    f.area = block[kAreaOffset];
    f.zenny = core::ReadLe32(block.data() + kZennyOffset);
    f.level = block[kLevelOffset];
    f.exp = core::ReadLe32(block.data() + kExpOffset);
    f.play_time_hours = block[kTimeHourOffset];
    f.play_time_minutes = block[kTimeMinOffset];
    f.play_time_seconds = block[kTimeSecOffset];
    return f;
}

std::string SerializeTOML(const SaveSlotFields& f)
{
    toml::table tbl;
    tbl.insert("slot", static_cast<std::int64_t>(f.slot));
    tbl.insert("filename", f.filename);
    tbl.insert("checksum", static_cast<std::int64_t>(f.checksum));
    tbl.insert("checksum_valid", f.checksum_valid);
    tbl.insert("area", static_cast<std::int64_t>(f.area.value_or(0U)));
    tbl.insert("zenny", static_cast<std::int64_t>(f.zenny.value_or(0U)));
    tbl.insert("level", static_cast<std::int64_t>(f.level.value_or(0U)));
    tbl.insert("exp", static_cast<std::int64_t>(f.exp.value_or(0U)));
    tbl.insert("play_time_hours", static_cast<std::int64_t>(f.play_time_hours.value_or(0U)));
    tbl.insert("play_time_minutes", static_cast<std::int64_t>(f.play_time_minutes.value_or(0U)));
    tbl.insert("play_time_seconds", static_cast<std::int64_t>(f.play_time_seconds.value_or(0U)));
    tbl.insert("raw_hex", f.raw_hex);
    std::ostringstream oss;
    oss << tbl << '\n';
    return oss.str();
}

std::string EscapeJSONString(std::string_view input)
{
    constexpr unsigned char kControlLimit = 0x20U;
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        const auto uc = static_cast<unsigned char>(ch);
        switch (uc)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (uc < kControlLimit)
            {
                out += std::format("\\u{:04x}", static_cast<unsigned>(uc));
            }
            else
            {
                out.push_back(static_cast<char>(uc));
            }
            break;
        }
    }
    return out;
}

std::string SerializeJSON(const SaveSlotFields& f)
{
    return std::format("{{\n"
                       "  \"slot\": {},\n"
                       "  \"filename\": \"{}\",\n"
                       "  \"checksum\": {},\n"
                       "  \"checksum_valid\": {},\n"
                       "  \"area\": {},\n"
                       "  \"zenny\": {},\n"
                       "  \"level\": {},\n"
                       "  \"exp\": {},\n"
                       "  \"play_time_hours\": {},\n"
                       "  \"play_time_minutes\": {},\n"
                       "  \"play_time_seconds\": {},\n"
                       "  \"raw_hex\": \"{}\"\n"
                       "}}\n",
                       f.slot, EscapeJSONString(f.filename), f.checksum,
                       f.checksum_valid ? "true" : "false", f.area.value_or(0U),
                       f.zenny.value_or(0U), f.level.value_or(0U), f.exp.value_or(0U),
                       f.play_time_hours.value_or(0U), f.play_time_minutes.value_or(0U),
                       f.play_time_seconds.value_or(0U), EscapeJSONString(f.raw_hex));
}

bool ReadTOMLBounded(toml::node_view<const toml::node> node, std::string_view field_name,
                     std::uint32_t max_val, std::optional<std::uint32_t>& out,
                     std::string& error_out)
{
    if (!node)
    {
        return true;
    }
    const auto v = node.value<std::int64_t>();
    if (!v || *v < 0 || !std::in_range<std::uint32_t>(*v) || std::cmp_greater(*v, max_val))
    {
        error_out = std::format("invalid value for \"{}\" (expected 0..{})", field_name, max_val);
        return false;
    }
    out = static_cast<std::uint32_t>(*v);
    return true;
}

bool ParseTOMLFields(std::string_view text, SaveSlotFields& out, std::string& error_out)
{
    toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        error_out = std::string(parsed.error().description());
        return false;
    }
    const toml::table& tbl = parsed.table();
    if (const auto slot_node = tbl["slot"])
    {
        const auto raw_slot = slot_node.value<std::int64_t>();
        if (!raw_slot || !std::in_range<int>(*raw_slot) || *raw_slot < 0)
        {
            error_out = "invalid \"slot\" value in TOML save";
            return false;
        }
        out.slot = static_cast<int>(*raw_slot);
    }
    else
    {
        out.slot = 0;
    }
    out.filename = tbl["filename"].value_or(std::string{});
    constexpr auto kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    if (!ReadTOMLBounded(tbl["area"], "area", kByteMask, out.area, error_out) ||
        !ReadTOMLBounded(tbl["zenny"], "zenny", kMaxU32, out.zenny, error_out) ||
        !ReadTOMLBounded(tbl["level"], "level", kByteMask, out.level, error_out) ||
        !ReadTOMLBounded(tbl["exp"], "exp", kMaxU32, out.exp, error_out) ||
        !ReadTOMLBounded(tbl["play_time_hours"], "play_time_hours", kByteMask, out.play_time_hours,
                         error_out) ||
        !ReadTOMLBounded(tbl["play_time_minutes"], "play_time_minutes", kByteMask,
                         out.play_time_minutes, error_out) ||
        !ReadTOMLBounded(tbl["play_time_seconds"], "play_time_seconds", kByteMask,
                         out.play_time_seconds, error_out))
    {
        return false;
    }
    out.raw_hex = tbl["raw_hex"].value_or(std::string{});
    return true;
}

bool DecodeJSONUnicodeEscape(std::string_view text, std::size_t& pos, std::string& out)
{
    constexpr std::size_t kUnicodeDigits = 4U;
    constexpr char32_t kSurrogateMin = 0xD800U;
    constexpr char32_t kSurrogateMax = 0xDFFFU;
    if (pos + kUnicodeDigits > text.size())
    {
        return false;
    }
    const auto bytes = core::HexDecode(text.substr(pos, kUnicodeDigits));
    if (!bytes || bytes->size() != 2U)
    {
        return false;
    }
    pos += kUnicodeDigits;
    const char32_t cp = core::ReadBe16(bytes->data());
    if (cp >= kSurrogateMin && cp <= kSurrogateMax)
    {
        return false;
    }
    core::AppendUTF8(out, cp);
    return true;
}

bool DecodeJSONEscape(std::string_view text, std::size_t& pos, std::string& out)
{
    if (pos >= text.size())
    {
        return false;
    }
    const char esc = text[pos++];
    switch (esc)
    {
    case '"':
    case '\\':
    case '/':
        out.push_back(esc);
        return true;
    case 'b':
        out.push_back('\b');
        return true;
    case 'f':
        out.push_back('\f');
        return true;
    case 'n':
        out.push_back('\n');
        return true;
    case 'r':
        out.push_back('\r');
        return true;
    case 't':
        out.push_back('\t');
        return true;
    case 'u':
        return DecodeJSONUnicodeEscape(text, pos, out);
    default:
        return false;
    }
}

std::optional<std::string> ParseJSONString(std::string_view text, std::size_t& pos)
{
    if (pos >= text.size() || text[pos] != '"')
    {
        return std::nullopt;
    }
    ++pos;
    std::string out;
    while (pos < text.size())
    {
        const char ch = text[pos++];
        if (ch == '"')
        {
            return out;
        }
        if (ch == '\\')
        {
            if (!DecodeJSONEscape(text, pos, out))
            {
                return std::nullopt;
            }
            continue;
        }
        out.push_back(ch);
    }
    return std::nullopt;
}

void SkipJSONWhitespace(std::string_view text, std::size_t& pos) noexcept
{
    while (pos < text.size() &&
           (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n'))
    {
        ++pos;
    }
}

void SkipJSONBracketed(std::string_view text, std::size_t& pos)
{
    int depth = 0;
    while (pos < text.size())
    {
        if (text[pos] == '"')
        {
            (void)ParseJSONString(text, pos);
            continue;
        }
        if (text[pos] == '{' || text[pos] == '[')
        {
            ++depth;
        }
        else if ((text[pos] == '}' || text[pos] == ']') && --depth == 0)
        {
            ++pos;
            return;
        }
        ++pos;
    }
}

void SkipJSONValue(std::string_view text, std::size_t& pos)
{
    SkipJSONWhitespace(text, pos);
    if (pos >= text.size())
    {
        return;
    }
    if (text[pos] == '"')
    {
        (void)ParseJSONString(text, pos);
        return;
    }
    if (text[pos] == '{' || text[pos] == '[')
    {
        SkipJSONBracketed(text, pos);
        return;
    }
    while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != ']')
    {
        ++pos;
    }
}

std::optional<std::string> ParseJSONNextKey(std::string_view text, std::size_t& pos)
{
    SkipJSONWhitespace(text, pos);
    if (pos < text.size() && text[pos] == ',')
    {
        ++pos;
        SkipJSONWhitespace(text, pos);
    }
    if (pos >= text.size() || text[pos] == '}')
    {
        return std::nullopt;
    }
    auto parsed_key = ParseJSONString(text, pos);
    if (!parsed_key)
    {
        return std::nullopt;
    }
    SkipJSONWhitespace(text, pos);
    if (pos >= text.size() || text[pos] != ':')
    {
        return std::nullopt;
    }
    ++pos;
    SkipJSONWhitespace(text, pos);
    if (pos >= text.size())
    {
        return std::nullopt;
    }
    return parsed_key;
}

std::optional<std::string> FindJSONValue(std::string_view text, std::string_view key)
{
    std::size_t pos = text.find('{');
    if (pos == std::string_view::npos)
    {
        return std::nullopt;
    }
    ++pos;
    while (pos < text.size())
    {
        const auto parsed_key = ParseJSONNextKey(text, pos);
        if (!parsed_key)
        {
            return std::nullopt;
        }
        if (*parsed_key == key)
        {
            if (text[pos] == '"')
            {
                return ParseJSONString(text, pos);
            }
            const std::size_t end_tok = text.find_first_of(",}\r\n \t", pos);
            return std::string(text.substr(
                pos, end_tok == std::string_view::npos ? text.size() - pos : end_tok - pos));
        }
        SkipJSONValue(text, pos);
    }
    return std::nullopt;
}

bool ReadJSONBounded(std::string_view text, std::string_view key, std::uint32_t max_val,
                     std::optional<std::uint32_t>& out, std::string& error_out)
{
    const auto val = FindJSONValue(text, key);
    if (!val)
    {
        return true;
    }
    std::uint32_t parsed = 0U;
    const auto [ptr, ec] = std::from_chars(val->data(), val->data() + val->size(), parsed);
    if (ec != std::errc{} || ptr != val->data() + val->size() || parsed > max_val)
    {
        error_out = std::format("invalid value for \"{}\" (expected 0..{})", key, max_val);
        return false;
    }
    out = parsed;
    return true;
}

bool ParseJSONFields(std::string_view text, SaveSlotFields& out, std::string& error_out)
{
    if (text.find('{') == std::string_view::npos)
    {
        error_out = "invalid JSON save file";
        return false;
    }
    std::optional<std::uint32_t> slot_val;
    if (!ReadJSONBounded(text, "slot", static_cast<std::uint32_t>(std::numeric_limits<int>::max()),
                         slot_val, error_out))
    {
        return false;
    }
    out.slot = slot_val ? static_cast<int>(*slot_val) : 0;
    if (const auto name = FindJSONValue(text, "filename"))
    {
        out.filename = std::string(*name);
    }
    constexpr auto kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    if (!ReadJSONBounded(text, "area", kByteMask, out.area, error_out) ||
        !ReadJSONBounded(text, "zenny", kMaxU32, out.zenny, error_out) ||
        !ReadJSONBounded(text, "level", kByteMask, out.level, error_out) ||
        !ReadJSONBounded(text, "exp", kMaxU32, out.exp, error_out) ||
        !ReadJSONBounded(text, "play_time_hours", kByteMask, out.play_time_hours, error_out) ||
        !ReadJSONBounded(text, "play_time_minutes", kByteMask, out.play_time_minutes, error_out) ||
        !ReadJSONBounded(text, "play_time_seconds", kByteMask, out.play_time_seconds, error_out))
    {
        return false;
    }
    if (const auto hex = FindJSONValue(text, "raw_hex"))
    {
        out.raw_hex = std::string(*hex);
    }
    return true;
}

bool ApplyFieldOverrides(const SaveSlotFields& f, std::span<std::uint8_t> block,
                         std::string& error_out)
{
    if (block.size() < kMinSaveBlockSize)
    {
        error_out = "save block buffer is smaller than 8192 bytes";
        return false;
    }
    if (f.area)
    {
        block[kAreaOffset] = static_cast<std::uint8_t>(*f.area);
    }
    if (f.zenny)
    {
        core::WriteLe32(block.data() + kZennyOffset, *f.zenny);
    }
    if (f.level)
    {
        block[kLevelOffset] = static_cast<std::uint8_t>(*f.level);
    }
    if (f.exp)
    {
        core::WriteLe32(block.data() + kExpOffset, *f.exp);
    }
    if (f.play_time_hours)
    {
        block[kTimeHourOffset] = static_cast<std::uint8_t>(*f.play_time_hours);
    }
    if (f.play_time_minutes)
    {
        block[kTimeMinOffset] = static_cast<std::uint8_t>(*f.play_time_minutes);
    }
    if (f.play_time_seconds)
    {
        block[kTimeSecOffset] = static_cast<std::uint8_t>(*f.play_time_seconds);
    }
    return true;
}

class SaveSlotCodecImpl final : public runtime::ISaveSlotCodec
{
public:
    [[nodiscard]] std::string_view DefaultSlotFilename() const noexcept override
    {
        return kDefaultSlotFilename;
    }

    [[nodiscard]] bool MatchesFilename(std::string_view filename) const noexcept override
    {
        return filename.find("BOF3") != std::string_view::npos;
    }

    [[nodiscard]] std::string ExportBlock(std::span<const std::uint8_t> block, int slot,
                                          std::string_view filename,
                                          runtime::SaveFormat format) const override
    {
        const SaveSlotFields fields = ExtractFields(block, slot, filename);
        return format == runtime::SaveFormat::JSON ? SerializeJSON(fields) : SerializeTOML(fields);
    }

    [[nodiscard]] bool ImportBlock(std::string_view text, runtime::SaveFormat format,
                                   std::span<std::uint8_t> block, int& io_slot,
                                   std::string& io_filename, std::string& error_out) const override
    {
        SaveSlotFields fields{};
        const bool parsed = (format == runtime::SaveFormat::JSON)
                                ? ParseJSONFields(text, fields, error_out)
                                : ParseTOMLFields(text, fields, error_out);
        if (!parsed)
        {
            return false;
        }
        if (io_slot < 0)
        {
            error_out = "save slot cannot be negative";
            return false;
        }
        if (io_slot == 0)
        {
            io_slot = fields.slot > 0 ? fields.slot : 1;
        }
        io_filename = fields.filename;
        if (!fields.raw_hex.empty())
        {
            const auto decoded = core::HexDecode(fields.raw_hex);
            if (!decoded || decoded->size() != block.size())
            {
                error_out = "raw_hex must be exactly 16384 hex characters (8192 bytes)";
                return false;
            }
            std::ranges::copy(*decoded, block.begin());
        }
        if (!ApplyFieldOverrides(fields, block, error_out))
        {
            return false;
        }
        UpdateSaveChecksum(block);
        return true;
    }
};

}

std::uint16_t ComputeSaveChecksum(std::span<const std::uint8_t> block)
{
    if (block.size() < kPayloadOffset + kPayloadLength)
    {
        return 0U;
    }
    std::uint32_t sum = 0U;
    for (std::uint32_t i = 0; i < kPayloadLength; ++i)
    {
        const std::uint32_t off = kPayloadOffset + i;
        if (off == kChecksumOffset || off == kChecksumOffset + 1U)
        {
            continue;
        }
        sum += block[off];
    }
    return static_cast<std::uint16_t>(sum & kU16Mask);
}

bool VerifySaveChecksum(std::span<const std::uint8_t> block)
{
    if (block.size() < kPayloadOffset + kPayloadLength)
    {
        return false;
    }
    const std::uint16_t stored = core::ReadLe16(block.data() + kChecksumOffset);
    return stored == ComputeSaveChecksum(block);
}

void UpdateSaveChecksum(std::span<std::uint8_t> block)
{
    if (block.size() < kPayloadOffset + kPayloadLength)
    {
        return;
    }
    core::WriteLe16(block.data() + kChecksumOffset, ComputeSaveChecksum(block));
}

const runtime::ISaveSlotCodec& SaveSlotCodec() noexcept
{
    static const SaveSlotCodecImpl s_codec{};
    return s_codec;
}

}
