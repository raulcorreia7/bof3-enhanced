#include "engine/runtime/saves/save_store.h"

#include "compat/psx/memcard/memcard.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/core/math/sha256.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr std::array<std::uint8_t, 8> kModernSaveMagic = {'B', 'O', 'F', '3', 'S', 'A', 'V', '\0'};
constexpr std::size_t kSHA256Bytes = 32U;
constexpr std::size_t kStoreHeaderBytes =
    kModernSaveMagic.size() + sizeof(std::uint32_t) + sizeof(std::uint32_t) + kSHA256Bytes;
constexpr std::uint32_t kModernSaveFlags = 0U;
constexpr std::string_view kPortableSlotPrefix = "slot_";
constexpr std::string_view kModernCardMarkerContents = "BOF3CARD\n";
constexpr int kDecimalBase = 10;

std::unexpected<SaveStoreError> MakeError(SaveStoreErrorCode code, std::string message)
{
    return std::unexpected(SaveStoreError{.code = code, .message = std::move(message)});
}

void AppendBytes(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> bytes)
{
    out.insert(out.end(), bytes.begin(), bytes.end());
}

void AppendLengthPrefixedBytes(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> bytes)
{
    core::endian::AppendLe<std::uint64_t>(out, static_cast<std::uint64_t>(bytes.size()));
    AppendBytes(out, bytes);
}

void AppendString(std::vector<std::uint8_t>& out, std::string_view text)
{
    const std::span<const std::uint8_t> raw(reinterpret_cast<const std::uint8_t*>(text.data()),
                                            text.size());
    AppendLengthPrefixedBytes(out, raw);
}

struct BodyReader
{
    std::span<const std::uint8_t> data;
    std::size_t pos = 0U;
    std::uint64_t total_size = 0U;
    bool need_more = false;

    [[nodiscard]] bool RemainingAtLeast(std::size_t n) const noexcept
    {
        return pos <= data.size() && n <= data.size() - pos;
    }

    [[nodiscard]] std::expected<std::span<const std::uint8_t>, SaveStoreError>
    ReadRaw(std::size_t n)
    {
        if (!RemainingAtLeast(n))
        {
            if (total_size > data.size() && pos <= total_size && n <= total_size - pos)
            {
                need_more = true;
            }
            return MakeError(SaveStoreErrorCode::CorruptData, "truncated modern save body");
        }
        const auto slice = data.subspan(pos, n);
        pos += n;
        return slice;
    }

    [[nodiscard]] std::expected<std::uint32_t, SaveStoreError> ReadU32()
    {
        auto raw = ReadRaw(sizeof(std::uint32_t));
        if (!raw)
        {
            return std::unexpected(std::move(raw.error()));
        }
        return core::endian::ReadLe32(raw->data());
    }

    [[nodiscard]] std::expected<std::uint64_t, SaveStoreError> ReadU64()
    {
        auto raw = ReadRaw(sizeof(std::uint64_t));
        if (!raw)
        {
            return std::unexpected(std::move(raw.error()));
        }
        return core::endian::ReadLe64(raw->data());
    }

    [[nodiscard]] std::expected<std::int64_t, SaveStoreError> ReadI64()
    {
        auto val = ReadU64();
        if (!val)
        {
            return std::unexpected(std::move(val.error()));
        }
        return static_cast<std::int64_t>(*val);
    }

    [[nodiscard]] std::expected<std::string, SaveStoreError> ReadString()
    {
        auto len = ReadU64();
        if (!len)
        {
            return std::unexpected(std::move(len.error()));
        }
        if (*len > data.size() - pos)
        {
            if (total_size > data.size() && *len <= total_size - pos)
            {
                need_more = true;
            }
            return MakeError(SaveStoreErrorCode::CorruptData, "string length exceeds save bounds");
        }
        auto raw = ReadRaw(static_cast<std::size_t>(*len));
        if (!raw)
        {
            return std::unexpected(std::move(raw.error()));
        }
        return std::string(reinterpret_cast<const char*>(raw->data()), raw->size());
    }

    [[nodiscard]] std::expected<std::vector<std::uint8_t>, SaveStoreError> ReadByteVec()
    {
        auto len = ReadU64();
        if (!len)
        {
            return std::unexpected(std::move(len.error()));
        }
        if (*len > data.size() - pos)
        {
            if (total_size > data.size() && *len <= total_size - pos)
            {
                need_more = true;
            }
            return MakeError(SaveStoreErrorCode::CorruptData, "payload length exceeds save bounds");
        }
        auto raw = ReadRaw(static_cast<std::size_t>(*len));
        if (!raw)
        {
            return std::unexpected(std::move(raw.error()));
        }
        return std::vector<std::uint8_t>(raw->begin(), raw->end());
    }
};

std::expected<void, SaveStoreError> ReadHeader(std::span<const std::uint8_t> bytes,
                                               std::span<const std::uint8_t>& body_out)
{
    if (bytes.size() < kStoreHeaderBytes)
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "modern save header is truncated");
    }
    if (!std::equal(kModernSaveMagic.begin(), kModernSaveMagic.end(), bytes.begin()))
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "modern save magic mismatch");
    }
    const std::size_t schema_off = kModernSaveMagic.size();
    const std::uint32_t schema = core::endian::ReadLe32(bytes.data() + schema_off);
    if (schema != kModernSaveSchemaVersion)
    {
        return MakeError(SaveStoreErrorCode::CorruptData,
                         std::format("unsupported modern save schema version {}", schema));
    }
    const std::size_t digest_off = schema_off + sizeof(std::uint32_t) + sizeof(std::uint32_t);
    const std::span<const std::uint8_t> expected_digest = bytes.subspan(digest_off, kSHA256Bytes);
    body_out = bytes.subspan(kStoreHeaderBytes);
    const auto actual_digest = core::hash::Sha256::Digest(body_out);
    if (!actual_digest ||
        !std::equal(expected_digest.begin(), expected_digest.end(), actual_digest->begin()))
    {
        return MakeError(SaveStoreErrorCode::ChecksumMismatch, "modern save SHA-256 mismatch");
    }
    return {};
}

void AppendPreview(std::vector<std::uint8_t>& body, const SavePreview& preview)
{
    AppendString(body, preview.area);
    core::endian::AppendLe<std::uint64_t>(body, static_cast<std::uint64_t>(preview.currency));
    core::endian::AppendLe<std::uint64_t>(body, static_cast<std::uint64_t>(preview.party.size()));
    for (const SavePartyMemberPreview& member : preview.party)
    {
        AppendString(body, member.name);
        core::endian::AppendLe<std::uint64_t>(body, static_cast<std::uint64_t>(member.level));
        core::endian::AppendLe<std::uint64_t>(body, static_cast<std::uint64_t>(member.hp));
        core::endian::AppendLe<std::uint64_t>(body, static_cast<std::uint64_t>(member.max_hp));
    }
    core::endian::AppendLe<std::uint64_t>(body,
                                          static_cast<std::uint64_t>(preview.mod_badges.size()));
    for (const std::string& badge : preview.mod_badges)
    {
        AppendString(body, badge);
    }
}

std::expected<SavePreview, SaveStoreError> ReadPreview(BodyReader& rd)
{
    SavePreview preview;
    auto area = rd.ReadString();
    auto currency = rd.ReadI64();
    auto party_count = rd.ReadU64();
    if (!area || !currency || !party_count)
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "corrupt modern save preview");
    }
    preview.area = std::move(*area);
    preview.currency = *currency;
    for (std::uint64_t i = 0U; i < *party_count; ++i)
    {
        auto name = rd.ReadString();
        auto level = rd.ReadI64();
        auto hp = rd.ReadI64();
        auto max_hp = rd.ReadI64();
        if (!name || !level || !hp || !max_hp)
        {
            return MakeError(SaveStoreErrorCode::CorruptData, "corrupt modern save party preview");
        }
        preview.party.push_back(SavePartyMemberPreview{
            .name = std::move(*name),
            .level = *level,
            .hp = *hp,
            .max_hp = *max_hp,
        });
    }
    auto badge_count = rd.ReadU64();
    if (!badge_count)
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "corrupt modern save mod badge count");
    }
    for (std::uint64_t i = 0U; i < *badge_count; ++i)
    {
        auto badge = rd.ReadString();
        if (!badge)
        {
            return MakeError(SaveStoreErrorCode::CorruptData, "corrupt modern save mod badge");
        }
        preview.mod_badges.push_back(std::move(*badge));
    }
    return preview;
}

std::expected<SaveMetadata, SaveStoreError> ReadMetadata(BodyReader& rd)
{
    SaveMetadata meta;
    auto slot_id = rd.ReadString();
    auto ps1_name = rd.ReadString();
    auto title = rd.ReadString();
    auto game_id = rd.ReadString();
    auto updated = rd.ReadI64();
    auto playtime = rd.ReadU64();
    if (!slot_id || !ps1_name || !title || !game_id || !updated || !playtime)
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "corrupt modern save metadata");
    }
    if (slot_id->empty())
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "modern save has empty slot_id");
    }
    auto preview = ReadPreview(rd);
    if (!preview)
    {
        return std::unexpected(std::move(preview.error()));
    }
    auto attr_count = rd.ReadU64();
    if (!attr_count)
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "corrupt modern save metadata");
    }
    meta.slot_id = std::move(*slot_id);
    meta.ps1_filename = std::move(*ps1_name);
    meta.title = std::move(*title);
    meta.game_id = std::move(*game_id);
    meta.updated_unix_sec = *updated;
    meta.playtime_ms = *playtime;
    meta.preview = std::move(*preview);
    for (std::uint64_t i = 0U; i < *attr_count; ++i)
    {
        auto key = rd.ReadString();
        auto val = rd.ReadString();
        if (!key || !val)
        {
            return MakeError(SaveStoreErrorCode::CorruptData, "corrupt modern save attribute");
        }
        meta.attributes.emplace_back(std::move(*key), std::move(*val));
    }
    return meta;
}

std::expected<std::vector<SaveSection>, SaveStoreError> ReadSections(BodyReader& rd)
{
    auto count = rd.ReadU64();
    if (!count)
    {
        return std::unexpected(std::move(count.error()));
    }
    std::vector<SaveSection> sections;
    for (std::uint64_t i = 0U; i < *count; ++i)
    {
        auto id = rd.ReadString();
        auto schema = rd.ReadU32();
        auto payload = rd.ReadByteVec();
        if (!id || !schema || !payload || id->empty())
        {
            return MakeError(SaveStoreErrorCode::CorruptData, "corrupt modern save section");
        }
        sections.push_back(SaveSection{
            .id = std::move(*id),
            .schema_version = *schema,
            .payload = std::move(*payload),
        });
    }
    return sections;
}

std::string EncodeSlotStem(std::string_view slot_id)
{
    return std::string(kPortableSlotPrefix) + core::string::HexEncode(core::hash::AsBytes(slot_id));
}

std::string EncodeSlotFilename(std::string_view slot_id)
{
    return EncodeSlotStem(slot_id) + std::string(kModernSaveExtension);
}

std::filesystem::path NextBackupPath(const std::filesystem::path& backup_dir,
                                     std::string_view slot_id)
{
    const std::string stem = EncodeSlotStem(slot_id);
    const std::string prefix = stem + ".bak.";
    std::uint64_t max_index = 0U;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(backup_dir, ec))
    {
        if (ec)
        {
            break;
        }
        const std::string name = core::fs::PathUTF8(entry.path().filename());
        if (!name.starts_with(prefix) || !name.ends_with(kModernSaveExtension))
        {
            continue;
        }
        const std::size_t digits_len = name.size() - prefix.size() - kModernSaveExtension.size();
        if (digits_len == 0U)
        {
            continue;
        }
        const std::string_view digits(name.data() + prefix.size(), digits_len);
        if (digits.front() == '0')
        {
            continue;
        }
        std::uint64_t parsed = 0U;
        const char* const end = digits.data() + digits.size();
        const auto [ptr, parse_ec] = std::from_chars(digits.data(), end, parsed);
        if (parse_ec == std::errc{} && ptr == end &&
            parsed < std::numeric_limits<std::uint64_t>::max() && parsed > max_index)
        {
            max_index = parsed;
        }
    }
    return backup_dir / std::format("{}.bak.{}{}", stem, max_index + 1U, kModernSaveExtension);
}

std::expected<void, SaveStoreError>
BackupIfExists(const ISaveStore& store, std::string_view slot_id, const BackupOptions& options)
{
    if (options.backup_dir.empty())
    {
        return {};
    }
    auto existing = store.LoadSlot(slot_id);
    if (!existing)
    {
        if (existing.error().code == SaveStoreErrorCode::NotFound)
        {
            return {};
        }
        return std::unexpected(std::move(existing.error()));
    }
    auto backup = BackupSaveSlot(store, slot_id, options);
    if (!backup)
    {
        return std::unexpected(std::move(backup.error()));
    }
    return {};
}

std::expected<void, SaveStoreError> SaveToDestination(SaveRecord& record, ISaveStore& store,
                                                      std::string_view slot_id,
                                                      const BackupOptions& options)
{
    if (auto backup = BackupIfExists(store, slot_id, options); !backup)
    {
        return backup;
    }
    record.meta.slot_id = slot_id;
    return store.SaveSlot(record);
}

bool IsValidModernCardName(std::string_view name) noexcept
{
    if (name.empty() || name == "." || name == "..")
    {
        return false;
    }
    constexpr std::size_t kForbiddenCharCount = 3U;
    return name.find_first_of("/\\\0", 0U, kForbiddenCharCount) == std::string_view::npos;
}

bool DirectoryContainsModernSave(const std::filesystem::path& dir)
{
    std::error_code ec;
    if (std::filesystem::exists(dir / kModernCardMarkerFilename, ec))
    {
        return true;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (!ec && entry.is_regular_file(ec) && entry.path().extension() == kModernSaveExtension)
        {
            return true;
        }
    }
    return false;
}

std::optional<int> ParseNumericMemCardSlot(std::string_view text) noexcept
{
    if (text.empty())
    {
        return std::nullopt;
    }
    int value = 0;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
        {
            return std::nullopt;
        }
        value = (value * kDecimalBase) + (ch - '0');
        if (std::cmp_greater(value, psx::kMemCardSlotCount))
        {
            return std::nullopt;
        }
    }
    return value >= 1 ? std::optional<int>(value) : std::nullopt;
}

std::expected<std::vector<std::uint8_t>, SaveStoreError>
ReadValidatedMemCard(const std::filesystem::path& path)
{
    std::error_code ec;
    if (!std::filesystem::exists(path, ec))
    {
        return MakeError(SaveStoreErrorCode::NotFound,
                         std::format("memory card not found: {}", core::fs::PathUTF8(path)));
    }
    std::string io_err;
    auto bytes = core::fs::ReadFileBytes(path, &io_err, psx::kMemCardSize);
    if (!bytes)
    {
        return MakeError(SaveStoreErrorCode::IOError,
                         io_err.empty() ? "failed to read memory card" : std::move(io_err));
    }
    if (!psx::ValidateMemCardImage(*bytes))
    {
        return MakeError(
            SaveStoreErrorCode::CorruptData,
            std::format("invalid or corrupted PS1 memory card: {}", core::fs::PathUTF8(path)));
    }
    return std::move(*bytes);
}

std::optional<int> FindMemCardSlot(std::span<const std::uint8_t> card, std::string_view slot_id)
{
    if (const auto numeric = ParseNumericMemCardSlot(slot_id))
    {
        return numeric;
    }
    for (const psx::MemCardSlotInfo& info : psx::ListMemCardSlots(card))
    {
        if (info.filename == slot_id)
        {
            return info.first_slot;
        }
    }
    return std::nullopt;
}

std::expected<std::vector<std::uint8_t>, SaveStoreError>
LoadOrCreateMemCard(const std::filesystem::path& path)
{
    std::error_code ec;
    if (!std::filesystem::exists(path, ec))
    {
        std::vector<std::uint8_t> blank;
        psx::FormatBlankMemCard(blank);
        return blank;
    }
    return ReadValidatedMemCard(path);
}

std::expected<void, SaveStoreError> WriteMemCardAtomic(const std::filesystem::path& path,
                                                       std::span<const std::uint8_t> card)
{
    std::string io_err;
    if (!core::fs::WriteFileAtomic(path, card, &io_err))
    {
        return MakeError(SaveStoreErrorCode::IOError,
                         io_err.empty() ? "failed to write memory card" : std::move(io_err));
    }
    return {};
}

std::string ResolveSlotFilename(const SaveRecord& record)
{
    if (!record.meta.ps1_filename.empty())
    {
        return record.meta.ps1_filename;
    }
    return std::string(kDefaultRetailPs1Filename);
}
} // namespace

const SaveSection* SaveRecord::FindSection(std::string_view id) const noexcept
{
    const auto it = std::ranges::find(sections, id, &SaveSection::id);
    return it != sections.end() ? &*it : nullptr;
}

void SaveRecord::UpsertSection(SaveSection section)
{
    const auto it = std::ranges::find(sections, section.id, &SaveSection::id);
    if (it != sections.end())
    {
        *it = std::move(section);
        return;
    }
    sections.push_back(std::move(section));
}

bool SaveRecord::RemoveSection(std::string_view id)
{
    const auto it = std::ranges::find(sections, id, &SaveSection::id);
    if (it == sections.end())
    {
        return false;
    }
    sections.erase(it);
    return true;
}

std::expected<std::vector<std::uint8_t>, SaveStoreError>
SerializeModernSave(const SaveRecord& record)
{
    if (record.meta.slot_id.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument, "save slot_id must not be empty");
    }
    for (const SaveSection& section : record.sections)
    {
        if (section.id.empty())
        {
            return MakeError(SaveStoreErrorCode::InvalidArgument,
                             "save section id must not be empty");
        }
    }
    std::vector<std::uint8_t> body;
    AppendString(body, record.meta.slot_id);
    AppendString(body, record.meta.ps1_filename);
    AppendString(body, record.meta.title);
    AppendString(body, record.meta.game_id);
    core::endian::AppendLe<std::uint64_t>(body,
                                          static_cast<std::uint64_t>(record.meta.updated_unix_sec));
    core::endian::AppendLe<std::uint64_t>(body, record.meta.playtime_ms);
    AppendPreview(body, record.meta.preview);
    core::endian::AppendLe<std::uint64_t>(
        body, static_cast<std::uint64_t>(record.meta.attributes.size()));
    for (const auto& [key, val] : record.meta.attributes)
    {
        AppendString(body, key);
        AppendString(body, val);
    }
    AppendLengthPrefixedBytes(body, record.retail_payload);
    core::endian::AppendLe<std::uint64_t>(body, static_cast<std::uint64_t>(record.sections.size()));
    for (const SaveSection& section : record.sections)
    {
        AppendString(body, section.id);
        core::endian::AppendLe<std::uint32_t>(body, section.schema_version);
        AppendLengthPrefixedBytes(body, section.payload);
    }
    const auto digest = core::hash::Sha256::Digest(body);
    if (!digest)
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "failed to compute modern save SHA-256");
    }

    std::vector<std::uint8_t> out;
    out.reserve(kStoreHeaderBytes + body.size());
    AppendBytes(out, kModernSaveMagic);
    core::endian::AppendLe<std::uint32_t>(out, kModernSaveSchemaVersion);
    core::endian::AppendLe<std::uint32_t>(out, kModernSaveFlags);
    AppendBytes(out, *digest);
    AppendBytes(out, body);
    return out;
}

std::expected<SaveRecord, SaveStoreError> DeserializeModernSave(std::span<const std::uint8_t> bytes)
{
    std::span<const std::uint8_t> body;
    if (auto hdr = ReadHeader(bytes, body); !hdr)
    {
        return std::unexpected(std::move(hdr.error()));
    }
    BodyReader rd{.data = body};
    auto meta = ReadMetadata(rd);
    if (!meta)
    {
        return std::unexpected(std::move(meta.error()));
    }
    auto retail = rd.ReadByteVec();
    if (!retail)
    {
        return std::unexpected(std::move(retail.error()));
    }
    auto sections = ReadSections(rd);
    if (!sections)
    {
        return std::unexpected(std::move(sections.error()));
    }
    if (rd.pos != rd.data.size())
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "unexpected trailing bytes in save");
    }
    return SaveRecord{
        .meta = std::move(*meta),
        .retail_payload = std::move(*retail),
        .sections = std::move(*sections),
    };
}

ClassicMemCardSaveStore::ClassicMemCardSaveStore(std::filesystem::path memcard_path)
    : ISaveStore(std::move(memcard_path))
{
}

std::optional<std::size_t> ClassicMemCardSaveStore::MaxSlots() const noexcept
{
    return psx::kMemCardSlotCount;
}

std::expected<std::vector<SaveSlotInfo>, SaveStoreError> ClassicMemCardSaveStore::ListSlots() const
{
    std::error_code ec;
    if (!std::filesystem::exists(m_location, ec))
    {
        return std::vector<SaveSlotInfo>{};
    }
    auto card = ReadValidatedMemCard(m_location);
    if (!card)
    {
        return std::unexpected(std::move(card.error()));
    }
    std::vector<SaveSlotInfo> out;
    for (const psx::MemCardSlotInfo& slot : psx::ListMemCardSlots(*card))
    {
        out.push_back(SaveSlotInfo{
            .meta =
                SaveMetadata{
                    .slot_id = std::to_string(slot.first_slot),
                    .ps1_filename = slot.filename,
                    .title = slot.filename,
                    .game_id = {},
                    .updated_unix_sec = 0,
                    .playtime_ms = 0U,
                    .preview = {},
                    .attributes = {},
                },
            .retail_bytes = slot.byte_size,
            .section_count = 0U,
            .backend = SaveBackendKind::ClassicMemCard,
        });
    }
    return out;
}

std::expected<SaveRecord, SaveStoreError>
ClassicMemCardSaveStore::LoadSlot(std::string_view slot_id) const
{
    auto card = ReadValidatedMemCard(m_location);
    if (!card)
    {
        return std::unexpected(std::move(card.error()));
    }
    const auto slot = FindMemCardSlot(*card, slot_id);
    if (!slot)
    {
        return MakeError(SaveStoreErrorCode::NotFound,
                         std::format("memory card slot not found: {}", slot_id));
    }
    auto payload = psx::ReadMemCardSlotPayload(*card, *slot);
    if (!payload)
    {
        return MakeError(SaveStoreErrorCode::NotFound,
                         std::format("memory card slot is empty: {}", *slot));
    }
    std::string ps1_name = psx::ReadMemCardSlotFilename(*card, *slot);
    return SaveRecord{
        .meta =
            SaveMetadata{
                .slot_id = std::to_string(*slot),
                .ps1_filename = ps1_name,
                .title = ps1_name,
                .game_id = {},
                .updated_unix_sec = 0,
                .playtime_ms = 0U,
                .preview = {},
                .attributes = {},
            },
        .retail_payload = std::move(*payload),
        .sections = {},
    };
}

std::expected<void, SaveStoreError> ClassicMemCardSaveStore::SaveSlot(const SaveRecord& record)
{
    if (!record.sections.empty())
    {
        return MakeError(SaveStoreErrorCode::UnsupportedFeature,
                         "classic PS1 memory cards cannot store extension sections");
    }
    if (record.retail_payload.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument, "retail_payload must not be empty");
    }
    const std::size_t max_bytes = psx::kMemCardSlotCount * psx::kMemCardBlockSize;
    if (record.retail_payload.size() > max_bytes)
    {
        return MakeError(SaveStoreErrorCode::CapacityExceeded,
                         "save payload exceeds 15-block PS1 memory card capacity");
    }
    auto card = LoadOrCreateMemCard(m_location);
    if (!card)
    {
        return std::unexpected(std::move(card.error()));
    }
    const auto slot = FindMemCardSlot(*card, record.meta.slot_id);
    if (!slot)
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument,
                         std::format("classic memcard slot_id must be 1..{} or existing filename",
                                     psx::kMemCardSlotCount));
    }
    const std::string filename = ResolveSlotFilename(record);
    if (!psx::WriteMemCardSlotPayload(*card, *slot, filename, record.retail_payload))
    {
        return MakeError(SaveStoreErrorCode::CapacityExceeded,
                         std::format("insufficient free blocks or invalid slot {}", *slot));
    }
    return WriteMemCardAtomic(m_location, *card);
}

std::expected<void, SaveStoreError> ClassicMemCardSaveStore::DeleteSlot(std::string_view slot_id)
{
    auto card = ReadValidatedMemCard(m_location);
    if (!card)
    {
        return std::unexpected(std::move(card.error()));
    }
    const auto slot = FindMemCardSlot(*card, slot_id);
    if (!slot || !psx::EraseMemCardSlot(*card, *slot))
    {
        return MakeError(SaveStoreErrorCode::NotFound,
                         std::format("memory card slot not found: {}", slot_id));
    }
    return WriteMemCardAtomic(m_location, *card);
}

ModernSaveStore::ModernSaveStore(std::filesystem::path root_dir) : ISaveStore(std::move(root_dir))
{
}

namespace
{
constexpr std::size_t kInitialSlotMetaBytes = 4096U;
constexpr std::uint64_t kMinSlotSectionBytes =
    sizeof(std::uint64_t) + 1U + sizeof(std::uint32_t) + sizeof(std::uint64_t);

bool ReadValidatedModernHeader(std::FILE* file, std::uint64_t body_size,
                               std::span<std::uint8_t> stack_buf,
                               std::span<const std::uint8_t>& body_prefix)
{
    const auto first_want = static_cast<std::size_t>(
        std::min<std::uint64_t>(body_size, kInitialSlotMetaBytes) + kStoreHeaderBytes);
    const std::size_t first_got = std::fread(stack_buf.data(), 1U, first_want, file);
    if (first_got < kStoreHeaderBytes ||
        !std::equal(kModernSaveMagic.begin(), kModernSaveMagic.end(), stack_buf.begin()) ||
        core::endian::ReadLe32(stack_buf.data() + kModernSaveMagic.size()) !=
            kModernSaveSchemaVersion)
    {
        return false;
    }
    body_prefix = std::span<const std::uint8_t>(stack_buf.data() + kStoreHeaderBytes,
                                                first_got - kStoreHeaderBytes);
    return true;
}

bool ReadModernMetaAndRetailLen(std::FILE* file, std::uint64_t body_size,
                                std::span<const std::uint8_t>& body_prefix,
                                std::vector<std::uint8_t>& grown, SaveMetadata& out_meta,
                                std::uint64_t& out_retail_len, std::size_t& out_after_retail_len)
{
    for (;;)
    {
        BodyReader rd{.data = body_prefix, .total_size = body_size};
        auto meta = ReadMetadata(rd);
        std::expected<std::uint64_t, SaveStoreError> retail_len;
        if (meta)
        {
            retail_len = rd.ReadU64();
        }
        if (meta && retail_len)
        {
            out_meta = std::move(*meta);
            out_retail_len = *retail_len;
            out_after_retail_len = rd.pos;
            return true;
        }
        if (!rd.need_more || body_prefix.size() >= body_size)
        {
            return false;
        }
        const std::uint64_t next_cap =
            std::min<std::uint64_t>(body_size, std::max<std::uint64_t>(body_prefix.size() * 2U,
                                                                       kInitialSlotMetaBytes * 2U));
        if (next_cap <= body_prefix.size() ||
            next_cap > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()))
        {
            return false;
        }
        const std::size_t cur_len = body_prefix.size();
        const auto want_more = static_cast<std::size_t>(next_cap - cur_len);
        const bool was_empty = grown.empty();
        grown.resize(static_cast<std::size_t>(next_cap));
        if (was_empty)
        {
            std::memcpy(grown.data(), body_prefix.data(), cur_len);
        }
        const std::size_t got_more = std::fread(grown.data() + cur_len, 1U, want_more, file);
        if (got_more == 0U)
        {
            return false;
        }
        body_prefix = std::span<const std::uint8_t>(grown.data(), cur_len + got_more);
    }
}

bool ReadModernSectionCount(std::FILE* file, std::uint64_t body_size,
                            std::uint64_t section_count_rel,
                            std::span<const std::uint8_t> body_prefix, std::uint64_t& out_count)
{
    const std::uint64_t remaining = body_size - section_count_rel;
    if (remaining < sizeof(std::uint64_t))
    {
        return false;
    }
    if (section_count_rel <= body_prefix.size() &&
        sizeof(std::uint64_t) <= body_prefix.size() - section_count_rel)
    {
        out_count = core::endian::ReadLe64(body_prefix.data() +
                                           static_cast<std::size_t>(section_count_rel));
    }
    else
    {
        const std::uint64_t abs_off = kStoreHeaderBytes + section_count_rel;
        if (abs_off > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ||
            !core::fs::SeekFile(file, static_cast<std::int64_t>(abs_off)))
        {
            return false;
        }
        std::array<std::uint8_t, sizeof(std::uint64_t)> count_buf{};
        if (std::fread(count_buf.data(), 1U, count_buf.size(), file) != count_buf.size())
        {
            return false;
        }
        out_count = core::endian::ReadLe64(count_buf.data());
    }
    return out_count <= (remaining - sizeof(std::uint64_t)) / kMinSlotSectionBytes;
}
} // namespace

std::optional<SaveSlotInfo> ReadModernSaveSlotInfo(const std::filesystem::path& path,
                                                   std::uint64_t file_size)
{
    if (file_size < kStoreHeaderBytes + sizeof(std::uint64_t))
    {
        return std::nullopt;
    }
    const std::uint64_t body_size = file_size - kStoreHeaderBytes;
    const auto file = core::fs::OpenFile(path, "rb");
    if (!file)
    {
        return std::nullopt;
    }
    std::array<std::uint8_t, kStoreHeaderBytes + kInitialSlotMetaBytes> stack_buf{};
    std::span<const std::uint8_t> body_prefix;
    if (!ReadValidatedModernHeader(file.get(), body_size, stack_buf, body_prefix))
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> grown;
    SaveMetadata meta{};
    std::uint64_t retail_len = 0U;
    std::size_t after_retail_len = 0U;
    if (!ReadModernMetaAndRetailLen(file.get(), body_size, body_prefix, grown, meta, retail_len,
                                    after_retail_len) ||
        retail_len > body_size - after_retail_len)
    {
        return std::nullopt;
    }
    std::uint64_t section_count = 0U;
    if (!ReadModernSectionCount(file.get(), body_size, after_retail_len + retail_len, body_prefix,
                                section_count))
    {
        return std::nullopt;
    }
    return SaveSlotInfo{
        .meta = std::move(meta),
        .retail_bytes = retail_len,
        .section_count = static_cast<std::size_t>(section_count),
        .backend = SaveBackendKind::ModernContainer,
    };
}

std::expected<std::vector<SaveSlotInfo>, SaveStoreError> ModernSaveStore::ListSlots() const
{
    std::vector<SaveSlotInfo> out;
    std::error_code ec;
    if (m_location.empty() || !std::filesystem::is_directory(m_location, ec))
    {
        return out;
    }
    for (const auto& entry : std::filesystem::directory_iterator(m_location, ec))
    {
        if (ec)
        {
            break;
        }
        std::error_code entry_ec;
        if (!entry.is_regular_file(entry_ec) || entry_ec ||
            entry.path().extension() != kModernSaveExtension)
        {
            continue;
        }
        const std::uint64_t file_size = entry.file_size(entry_ec);
        if (entry_ec)
        {
            continue;
        }
        if (auto info = ReadModernSaveSlotInfo(entry.path(), file_size);
            info && entry.path().filename() == EncodeSlotFilename(info->meta.slot_id))
        {
            out.push_back(std::move(*info));
        }
    }
    std::ranges::sort(out, {}, [](const SaveSlotInfo& info) { return info.meta.slot_id; });
    return out;
}

std::expected<SaveRecord, SaveStoreError> ModernSaveStore::LoadSlot(std::string_view slot_id) const
{
    if (slot_id.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument, "slot_id must not be empty");
    }
    const std::filesystem::path path = m_location / EncodeSlotFilename(slot_id);
    std::error_code ec;
    if (!std::filesystem::exists(path, ec))
    {
        return MakeError(SaveStoreErrorCode::NotFound,
                         std::format("save slot not found: {}", slot_id));
    }
    std::string io_err;
    auto bytes = core::fs::ReadFileBytes(path, &io_err);
    if (!bytes)
    {
        return MakeError(SaveStoreErrorCode::IOError,
                         io_err.empty() ? "failed to read save file" : std::move(io_err));
    }
    auto record = DeserializeModernSave(*bytes);
    if (record && record->meta.slot_id != slot_id)
    {
        return MakeError(SaveStoreErrorCode::CorruptData, "save slot_id does not match filename");
    }
    return record;
}

std::expected<void, SaveStoreError> ModernSaveStore::SaveSlot(const SaveRecord& record)
{
    if (m_location.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument, "save root directory is empty");
    }
    auto encoded = SerializeModernSave(record);
    if (!encoded)
    {
        return std::unexpected(std::move(encoded.error()));
    }
    const std::filesystem::path path = m_location / EncodeSlotFilename(record.meta.slot_id);
    std::string io_err;
    if (!core::fs::WriteFileAtomic(path, *encoded, &io_err))
    {
        return MakeError(SaveStoreErrorCode::IOError,
                         io_err.empty() ? "failed to write save file" : std::move(io_err));
    }
    return {};
}

std::expected<void, SaveStoreError> ModernSaveStore::DeleteSlot(std::string_view slot_id)
{
    if (slot_id.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument, "slot_id must not be empty");
    }
    const std::filesystem::path path = m_location / EncodeSlotFilename(slot_id);
    std::error_code ec;
    if (!std::filesystem::remove(path, ec))
    {
        if (ec)
        {
            return MakeError(SaveStoreErrorCode::IOError, ec.message());
        }
        return MakeError(SaveStoreErrorCode::NotFound,
                         std::format("save slot not found: {}", slot_id));
    }
    return {};
}

std::unique_ptr<ISaveStore> MakeSaveStore(SaveBackendKind kind, std::filesystem::path location)
{
    switch (kind)
    {
    case SaveBackendKind::ClassicMemCard:
        return std::make_unique<ClassicMemCardSaveStore>(std::move(location));
    case SaveBackendKind::ModernContainer:
        return std::make_unique<ModernSaveStore>(std::move(location));
    }
    return nullptr;
}

std::expected<std::size_t, SaveStoreError>
ImportMemCardToStore(const std::filesystem::path& memcard_path, ISaveStore& dst_store,
                     std::string_view slot_prefix)
{
    const ClassicMemCardSaveStore src(memcard_path);
    auto slots = src.ListSlots();
    if (!slots)
    {
        return std::unexpected(std::move(slots.error()));
    }
    std::size_t imported = 0U;
    for (const SaveSlotInfo& info : *slots)
    {
        auto record = src.LoadSlot(info.meta.slot_id);
        if (!record)
        {
            return std::unexpected(std::move(record.error()));
        }
        record->meta.slot_id = std::string(slot_prefix) + info.meta.slot_id;
        if (auto saved = dst_store.SaveSlot(*record); !saved)
        {
            return std::unexpected(std::move(saved.error()));
        }
        ++imported;
    }
    return imported;
}

std::expected<void, SaveStoreError>
ExportRetailSliceToMemCard(const ISaveStore& src_store, std::string_view slot_id,
                           const std::filesystem::path& memcard_path, int target_mcr_slot,
                           std::string_view fallback_ps1_filename)
{
    if (target_mcr_slot < 1 || std::cmp_greater(target_mcr_slot, psx::kMemCardSlotCount))
    {
        return MakeError(
            SaveStoreErrorCode::InvalidArgument,
            std::format("target memory card slot must be 1..{}", psx::kMemCardSlotCount));
    }
    auto record = src_store.LoadSlot(slot_id);
    if (!record)
    {
        return std::unexpected(std::move(record.error()));
    }
    if (record->retail_payload.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument,
                         "source save record has no retail_payload to export");
    }
    SaveRecord retail_only;
    retail_only.meta.slot_id = std::to_string(target_mcr_slot);
    retail_only.meta.ps1_filename = record->meta.ps1_filename.empty()
                                        ? std::string(fallback_ps1_filename)
                                        : record->meta.ps1_filename;
    retail_only.retail_payload = std::move(record->retail_payload);
    ClassicMemCardSaveStore dst(memcard_path);
    return dst.SaveSlot(retail_only);
}

std::expected<std::filesystem::path, SaveStoreError>
BackupSaveSlot(const ISaveStore& store, std::string_view slot_id, const BackupOptions& options)
{
    if (slot_id.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument, "slot_id must not be empty");
    }
    if (options.backup_dir.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument, "backup_dir must not be empty");
    }
    auto record = store.LoadSlot(slot_id);
    if (!record)
    {
        return std::unexpected(std::move(record.error()));
    }
    auto encoded = SerializeModernSave(*record);
    if (!encoded)
    {
        return std::unexpected(std::move(encoded.error()));
    }
    std::filesystem::path backup_path = NextBackupPath(options.backup_dir, slot_id);
    std::string io_err;
    if (!core::fs::WriteFileAtomic(backup_path, *encoded, &io_err))
    {
        return MakeError(SaveStoreErrorCode::IOError,
                         io_err.empty() ? "failed to write save backup" : std::move(io_err));
    }
    return backup_path;
}

std::expected<void, SaveStoreError>
CopySaveSlot(const ISaveStore& src_store, std::string_view src_slot_id, ISaveStore& dst_store,
             std::string_view dst_slot_id, const BackupOptions& options)
{
    if (src_slot_id.empty() || dst_slot_id.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument,
                         "source and destination slot_id must not be empty");
    }
    auto record = src_store.LoadSlot(src_slot_id);
    if (!record)
    {
        return std::unexpected(std::move(record.error()));
    }
    return SaveToDestination(*record, dst_store, dst_slot_id, options);
}

std::expected<void, SaveStoreError>
MoveSaveSlot(ISaveStore& src_store, std::string_view src_slot_id, ISaveStore& dst_store,
             std::string_view dst_slot_id, const BackupOptions& options)
{
    if (src_slot_id.empty() || dst_slot_id.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument,
                         "source and destination slot_id must not be empty");
    }
    auto record = src_store.LoadSlot(src_slot_id);
    if (!record)
    {
        return std::unexpected(std::move(record.error()));
    }
    // A card can be open through multiple handles. Classic filenames also alias block numbers.
    const std::string source_id = std::move(record->meta.slot_id);
    std::error_code ec;
    const bool same_store =
        &src_store == &dst_store ||
        (src_store.Kind() == dst_store.Kind() && !src_store.m_location.empty() &&
         std::filesystem::equivalent(src_store.m_location, dst_store.m_location, ec));
    if (same_store)
    {
        if (source_id == dst_slot_id)
        {
            return {};
        }
        if (src_store.Kind() == SaveBackendKind::ClassicMemCard)
        {
            const auto destination = dst_store.LoadSlot(dst_slot_id);
            if (destination && destination->meta.slot_id == source_id)
            {
                return {};
            }
        }
    }
    if (auto saved = SaveToDestination(*record, dst_store, dst_slot_id, options); !saved)
    {
        return saved;
    }
    return src_store.DeleteSlot(source_id);
}

std::expected<void, SaveStoreError> BackupSwapPair(ISaveStore& store_a, std::string_view slot_a,
                                                   ISaveStore& store_b, std::string_view slot_b,
                                                   const BackupOptions& options)
{
    if (options.backup_dir.empty())
    {
        return {};
    }
    if (auto bak_a = BackupSaveSlot(store_a, slot_a, options); !bak_a)
    {
        return std::unexpected(std::move(bak_a.error()));
    }
    if (auto bak_b = BackupSaveSlot(store_b, slot_b, options); !bak_b)
    {
        return std::unexpected(std::move(bak_b.error()));
    }
    return {};
}

std::expected<void, SaveStoreError> SwapSaveSlots(ISaveStore& store_a, std::string_view slot_a,
                                                  ISaveStore& store_b, std::string_view slot_b,
                                                  const BackupOptions& options)
{
    if (slot_a.empty() || slot_b.empty())
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument, "swap slot_id must not be empty");
    }
    auto rec_a = store_a.LoadSlot(slot_a);
    if (!rec_a)
    {
        return std::unexpected(std::move(rec_a.error()));
    }
    auto rec_b = store_b.LoadSlot(slot_b);
    if (!rec_b)
    {
        return std::unexpected(std::move(rec_b.error()));
    }
    if (&store_a == &store_b && slot_a == slot_b)
    {
        return {};
    }
    if (auto backed_up = BackupSwapPair(store_a, slot_a, store_b, slot_b, options); !backed_up)
    {
        return std::unexpected(std::move(backed_up.error()));
    }
    SaveRecord new_a = *rec_b;
    new_a.meta.slot_id = std::string(slot_a);
    SaveRecord new_b = *rec_a;
    new_b.meta.slot_id = std::string(slot_b);
    if (auto write_a = store_a.SaveSlot(new_a); !write_a)
    {
        return std::unexpected(std::move(write_a.error()));
    }
    if (auto write_b = store_b.SaveSlot(new_b); !write_b)
    {
        if (const auto rollback = store_a.SaveSlot(*rec_a); !rollback)
        {
            return std::unexpected(std::move(write_b.error()));
        }
        return std::unexpected(std::move(write_b.error()));
    }
    return {};
}

std::expected<std::filesystem::path, SaveStoreError>
DeleteSaveSlotWithBackup(ISaveStore& store, std::string_view slot_id, const BackupOptions& options)
{
    auto backup_path = BackupSaveSlot(store, slot_id, options);
    if (!backup_path)
    {
        return std::unexpected(std::move(backup_path.error()));
    }
    if (auto deleted = store.DeleteSlot(slot_id); !deleted)
    {
        return std::unexpected(std::move(deleted.error()));
    }
    return backup_path;
}

std::expected<std::vector<std::filesystem::path>, SaveStoreError>
ListModernCardStores(const std::filesystem::path& cards_root)
{
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    if (cards_root.empty() || !std::filesystem::is_directory(cards_root, ec))
    {
        return out;
    }
    for (const auto& entry : std::filesystem::directory_iterator(cards_root, ec))
    {
        if (ec)
        {
            return MakeError(SaveStoreErrorCode::IOError, ec.message());
        }
        if (entry.is_directory(ec) && DirectoryContainsModernSave(entry.path()))
        {
            out.push_back(entry.path());
        }
    }
    std::ranges::sort(out);
    return out;
}

std::expected<std::filesystem::path, SaveStoreError>
CreateModernCardStore(const std::filesystem::path& cards_root, std::string_view card_name)
{
    if (cards_root.empty() || !IsValidModernCardName(card_name))
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument,
                         "cards_root and card_name must be valid non-empty names");
    }
    std::filesystem::path card_dir = cards_root / std::string(card_name);
    const std::filesystem::path marker = card_dir / kModernCardMarkerFilename;
    std::error_code ec;
    if (std::filesystem::exists(marker, ec))
    {
        return MakeError(SaveStoreErrorCode::InvalidArgument,
                         std::format("modern card already exists: {}", card_name));
    }
    const std::span<const std::uint8_t> raw(
        reinterpret_cast<const std::uint8_t*>(kModernCardMarkerContents.data()),
        kModernCardMarkerContents.size());
    std::string io_err;
    if (!core::fs::WriteFileAtomic(marker, raw, &io_err))
    {
        return MakeError(SaveStoreErrorCode::IOError,
                         io_err.empty() ? "failed to create modern card" : std::move(io_err));
    }
    return card_dir;
}

} // namespace runtime
