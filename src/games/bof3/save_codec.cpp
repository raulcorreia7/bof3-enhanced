#include "games/bof3/save_codec.h"

#include "engine/core/json/json.h"
#include "engine/core/math/endian.h"
#include "engine/core/text/strings.h"
#include "engine/core/toml/toml.h"
#include "sdk/runtime/save_codec.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
    f.raw_hex = core::string::HexEncode(block);
    if (block.size() < kMinSaveBlockSize)
    {
        return f;
    }
    f.checksum = core::endian::ReadLe16(block.data() + kChecksumOffset);
    f.checksum_valid = VerifySaveChecksum(block);
    f.area = block[kAreaOffset];
    f.zenny = core::endian::ReadLe32(block.data() + kZennyOffset);
    f.level = block[kLevelOffset];
    f.exp = core::endian::ReadLe32(block.data() + kExpOffset);
    f.play_time_hours = block[kTimeHourOffset];
    f.play_time_minutes = block[kTimeMinOffset];
    f.play_time_seconds = block[kTimeSecOffset];
    return f;
}

void AppendTomlString(std::string& out, std::string_view value)
{
    core::toml::AppendString(out, value);
}

std::string SerializeTOML(const SaveSlotFields& f)
{
    std::string out;
    out.reserve(f.raw_hex.size() + 256U);
    out.append(std::format(
        "area = {}\nchecksum = {}\nchecksum_valid = {}\nexp = {}\nfilename = ",
        static_cast<std::int64_t>(f.area.value_or(0U)), static_cast<std::int64_t>(f.checksum),
        f.checksum_valid ? "true" : "false", static_cast<std::int64_t>(f.exp.value_or(0U))));
    AppendTomlString(out, f.filename);
    out.append(std::format(
        "\nlevel = {}\nplay_time_hours = {}\nplay_time_minutes = {}\nplay_time_seconds = "
        "{}\nraw_hex = ",
        static_cast<std::int64_t>(f.level.value_or(0U)),
        static_cast<std::int64_t>(f.play_time_hours.value_or(0U)),
        static_cast<std::int64_t>(f.play_time_minutes.value_or(0U)),
        static_cast<std::int64_t>(f.play_time_seconds.value_or(0U))));
    AppendTomlString(out, f.raw_hex);
    out.append(std::format("\nslot = {}\nzenny = {}\n", static_cast<std::int64_t>(f.slot),
                           static_cast<std::int64_t>(f.zenny.value_or(0U))));
    return out;
}

std::string SerializeJSON(const SaveSlotFields& f)
{
    core::json::Value::Object obj;
    obj.reserve(12U);
    obj.emplace_back("slot", core::json::Value{static_cast<std::int64_t>(f.slot)});
    obj.emplace_back("filename", core::json::Value{f.filename});
    obj.emplace_back("checksum", core::json::Value{static_cast<std::uint64_t>(f.checksum)});
    obj.emplace_back("checksum_valid", core::json::Value{f.checksum_valid});
    obj.emplace_back("area", core::json::Value{static_cast<std::uint64_t>(f.area.value_or(0U))});
    obj.emplace_back("zenny", core::json::Value{static_cast<std::uint64_t>(f.zenny.value_or(0U))});
    obj.emplace_back("level", core::json::Value{static_cast<std::uint64_t>(f.level.value_or(0U))});
    obj.emplace_back("exp", core::json::Value{static_cast<std::uint64_t>(f.exp.value_or(0U))});
    obj.emplace_back("play_time_hours",
                     core::json::Value{static_cast<std::uint64_t>(f.play_time_hours.value_or(0U))});
    obj.emplace_back("play_time_minutes", core::json::Value{static_cast<std::uint64_t>(
                                              f.play_time_minutes.value_or(0U))});
    obj.emplace_back("play_time_seconds", core::json::Value{static_cast<std::uint64_t>(
                                              f.play_time_seconds.value_or(0U))});
    obj.emplace_back("raw_hex", core::json::Value{f.raw_hex});
    return core::json::Serialize(core::json::Value{std::move(obj)}, true) + '\n';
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

bool ReadJSONBounded(const core::json::Value& obj, std::string_view key, std::uint32_t max_val,
                     std::optional<std::uint32_t>& out, std::string& error_out)
{
    const core::json::Value* node = obj.Find(key);
    if (node == nullptr)
    {
        return true;
    }
    const auto parsed = node->AsU64();
    if (!parsed || *parsed > max_val)
    {
        error_out = std::format("invalid value for \"{}\" (expected 0..{})", key, max_val);
        return false;
    }
    out = static_cast<std::uint32_t>(*parsed);
    return true;
}

bool ParseJSONFields(std::string_view text, SaveSlotFields& out, std::string& error_out)
{
    const auto parsed = core::json::Parse(text);
    if (!parsed || !parsed->IsObject())
    {
        error_out = "invalid JSON save file";
        return false;
    }
    std::optional<std::uint32_t> slot_val;
    if (!ReadJSONBounded(*parsed, "slot",
                         static_cast<std::uint32_t>(std::numeric_limits<int>::max()), slot_val,
                         error_out))
    {
        return false;
    }
    out.slot = slot_val ? static_cast<int>(*slot_val) : 0;
    if (const core::json::Value* name_val = parsed->Find("filename"))
    {
        if (const auto name = name_val->AsString())
        {
            out.filename = std::string(*name);
        }
    }
    constexpr auto kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    if (!ReadJSONBounded(*parsed, "area", kByteMask, out.area, error_out) ||
        !ReadJSONBounded(*parsed, "zenny", kMaxU32, out.zenny, error_out) ||
        !ReadJSONBounded(*parsed, "level", kByteMask, out.level, error_out) ||
        !ReadJSONBounded(*parsed, "exp", kMaxU32, out.exp, error_out) ||
        !ReadJSONBounded(*parsed, "play_time_hours", kByteMask, out.play_time_hours, error_out) ||
        !ReadJSONBounded(*parsed, "play_time_minutes", kByteMask, out.play_time_minutes,
                         error_out) ||
        !ReadJSONBounded(*parsed, "play_time_seconds", kByteMask, out.play_time_seconds, error_out))
    {
        return false;
    }
    if (const core::json::Value* hex_val = parsed->Find("raw_hex"))
    {
        if (const auto hex = hex_val->AsString())
        {
            out.raw_hex = std::string(*hex);
        }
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
        core::endian::WriteLe32(block.data() + kZennyOffset, *f.zenny);
    }
    if (f.level)
    {
        block[kLevelOffset] = static_cast<std::uint8_t>(*f.level);
    }
    if (f.exp)
    {
        core::endian::WriteLe32(block.data() + kExpOffset, *f.exp);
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

const char* SaveCodecDefaultFilename(const void* /*ctx*/) noexcept
{
    return kDefaultSlotFilename.data();
}

bool SaveCodecMatchesFilename(const void* /*ctx*/, const char* filename,
                              std::size_t filename_len) noexcept
{
    if (filename == nullptr || filename_len == 0U)
    {
        return false;
    }
    return std::string_view(filename, filename_len).find("BOF3") != std::string_view::npos;
}

bool SaveCodecExportBlock(const void* /*ctx*/, const std::uint8_t* block, std::size_t block_size,
                          int slot, const char* filename, std::size_t filename_len,
                          runtime::SaveFormat format, runtime::AbiBufferSink out_text) noexcept
{
    if ((block_size > 0U && block == nullptr) || (filename_len > 0U && filename == nullptr))
    {
        return false;
    }
    const std::string_view name =
        filename != nullptr ? std::string_view(filename, filename_len) : std::string_view{};
    const SaveSlotFields fields = ExtractFields({block, block_size}, slot, name);
    const std::string text =
        format == runtime::SaveFormat::JSON ? SerializeJSON(fields) : SerializeTOML(fields);
    return out_text.WriteString(text);
}

bool SaveCodecImportBlock(const void* /*ctx*/, const char* text, std::size_t text_len,
                          runtime::SaveFormat format, std::uint8_t* block, std::size_t block_size,
                          int* io_slot, runtime::AbiBufferSink out_filename,
                          runtime::AbiBufferSink out_error) noexcept
{
    if ((text_len > 0U && text == nullptr) || (block_size > 0U && block == nullptr) ||
        io_slot == nullptr)
    {
        (void)out_error.WriteString("invalid save slot import arguments");
        return false;
    }
    std::string error_out;
    SaveSlotFields fields{};
    const std::string_view input =
        text != nullptr ? std::string_view(text, text_len) : std::string_view{};
    const bool parsed = (format == runtime::SaveFormat::JSON)
                            ? ParseJSONFields(input, fields, error_out)
                            : ParseTOMLFields(input, fields, error_out);
    if (!parsed)
    {
        (void)out_error.WriteString(error_out);
        return false;
    }
    if (*io_slot < 0)
    {
        (void)out_error.WriteString("save slot cannot be negative");
        return false;
    }
    if (*io_slot == 0)
    {
        *io_slot = fields.slot > 0 ? fields.slot : 1;
    }
    (void)out_filename.WriteString(fields.filename);
    const std::span<std::uint8_t> block_span(block, block_size);
    if (!fields.raw_hex.empty())
    {
        const auto decoded = core::string::HexDecode(fields.raw_hex);
        if (!decoded || decoded->size() != block_span.size())
        {
            (void)out_error.WriteString(
                "raw_hex must be exactly 16384 hex characters (8192 bytes)");
            return false;
        }
        std::ranges::copy(*decoded, block_span.begin());
    }
    if (!ApplyFieldOverrides(fields, block_span, error_out))
    {
        (void)out_error.WriteString(error_out);
        return false;
    }
    UpdateSaveChecksum(block_span);
    return true;
}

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
    const std::uint16_t stored = core::endian::ReadLe16(block.data() + kChecksumOffset);
    return stored == ComputeSaveChecksum(block);
}

void UpdateSaveChecksum(std::span<std::uint8_t> block)
{
    if (block.size() < kPayloadOffset + kPayloadLength)
    {
        return;
    }
    core::endian::WriteLe16(block.data() + kChecksumOffset, ComputeSaveChecksum(block));
}

const runtime::SaveSlotCodecApi& SaveSlotCodec() noexcept
{
    static constexpr runtime::SaveSlotCodecApi s_codec{
        .default_slot_filename = &SaveCodecDefaultFilename,
        .matches_filename = &SaveCodecMatchesFilename,
        .export_block = &SaveCodecExportBlock,
        .import_block = &SaveCodecImportBlock,
    };
    return s_codec;
}

}
