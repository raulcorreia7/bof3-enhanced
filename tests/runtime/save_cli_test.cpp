#include "game/save_codec.h"

#include "../test_util.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/endian.h"
#include "engine/rewind/snapshot_codec.h"
#include "engine/runtime/saves/save_store.h"
#include "engine/saves/save_cli.h"
#include "engine/saves/save_transfer.h"
#include "engine/settings/options.h"
#include "psx/memcard/memcard.h"
#include "sdk/runtime/save_codec.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime::test
{
namespace
{
namespace fs = std::filesystem;

constexpr std::uint32_t kInitialZenny = 12345U;
constexpr std::uint32_t kEditedZenny = 999999U;
constexpr std::uint8_t kInitialLevel = 7U;
constexpr std::uint8_t kEditedLevel = 42U;
constexpr std::uint32_t kInitialExp = 2500U;
constexpr std::size_t kZennyOffset = 0x878U;
constexpr std::size_t kLevelOffset = 0xEA8U;
constexpr std::size_t kExpOffset = 0xEB0U;

std::vector<std::uint8_t> BuildSampleCard()
{
    std::vector<std::uint8_t> card;
    psx::FormatBlankMemCard(card);
    psx::WriteMemCardSlotEntry(card, 2, "BASLUS-00422BOF30001");

    auto block = std::span(card).subspan(2U * psx::kMemCardBlockSize, psx::kMemCardBlockSize);
    block[0] = 'S';
    block[1] = 'C';
    core::endian::WriteLe32(block.data() + kZennyOffset, kInitialZenny);
    block[kLevelOffset] = kInitialLevel;
    core::endian::WriteLe32(block.data() + kExpOffset, kInitialExp);
    bof3::UpdateSaveChecksum(block);
    return card;
}

void ReplaceOnce(std::string& text, std::string_view from, std::string_view to)
{
    if (const std::size_t pos = text.find(from); pos != std::string::npos)
    {
        text.replace(pos, from.size(), to);
    }
}

struct RoundTripSpec
{
    const char* tag;
    const char* exported_name;
    const char* out_mcr_name;
    int export_slot;
    int import_slot;
    runtime::SaveFormat format;
    std::string_view find_zenny;
    std::string_view replace_zenny;
    std::string_view find_level;
    std::string_view replace_level;
    bool check_level_and_exp;
};

void TestFormatRoundTrip(const RoundTripSpec& spec)
{
    const fs::path dir = test_util::MakeTempDir(spec.tag);
    const fs::path mcr = dir / "card1.mcr";
    const fs::path exported = dir / spec.exported_name;
    const fs::path out_mcr = dir / spec.out_mcr_name;

    const auto& codec = bof3::SaveSlotCodec();
    std::string err;
    CHECK(core::fs::WriteFileAtomic(mcr, BuildSampleCard(), &err));
    CHECK(ExportMcrSlot(codec, mcr, exported, spec.export_slot, spec.format, err));

    auto raw = core::fs::ReadFileBytes(exported, &err);
    CHECK(raw.has_value());
    if (!raw)
    {
        fs::remove_all(dir);
        return;
    }
    std::string text(reinterpret_cast<const char*>(raw->data()), raw->size());
    CHECK(text.find(spec.find_zenny) != std::string::npos);
    ReplaceOnce(text, spec.find_zenny, spec.replace_zenny);
    if (!spec.find_level.empty())
    {
        CHECK(text.find(spec.find_level) != std::string::npos);
        ReplaceOnce(text, spec.find_level, spec.replace_level);
    }
    CHECK(core::fs::WriteFileAtomic(
        exported,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()),
                                      text.size()),
        &err));

    CHECK(ImportMcrSlot(codec, out_mcr, exported, spec.import_slot, spec.format, err));
    const auto updated = core::fs::ReadFileBytes(out_mcr, &err);
    CHECK(updated.has_value());
    if (updated)
    {
        CHECK(updated->size() == psx::kMemCardSize);
        const auto block = std::span(*updated).subspan(static_cast<std::size_t>(spec.import_slot) *
                                                           psx::kMemCardBlockSize,
                                                       psx::kMemCardBlockSize);
        CHECK(core::endian::ReadLe32(block.data() + kZennyOffset) == kEditedZenny);
        if (spec.check_level_and_exp)
        {
            CHECK(block[kLevelOffset] == kEditedLevel);
            CHECK(core::endian::ReadLe32(block.data() + kExpOffset) == kInitialExp);
        }
        CHECK(bof3::VerifySaveChecksum(block));
    }
    fs::remove_all(dir);
}

TEST_CASE("save share: independent little-endian frames and limits")
{
    // Python struct.pack, zlib.crc32 and Zstandard, independent of the encoder.
    auto state = DecodeSaveString("BOF3S1:KLUv_SAVqQAAQjNTVgEDAAAFAAAA-9KTo3N0YXRl");
    CHECK((state && state->kind == SaveShareKind::State &&
           std::string(state->bytes.begin(), state->bytes.end()) == "state"));
    for (auto invalid :
         {"BOF3S1:KLUv_SAVqQAA_zNTVgEDAAAFAAAA-9KTo3N0YXRl", // magic
          "BOF3S1:KLUv_SAVqQAAQjNTVv8DAAAFAAAA-9KTo3N0YXRl", // version
          "BOF3S1:KLUv_SAVqQAAQjNTVgH_AAAFAAAA-9KTo3N0YXRl", // kind
          "BOF3S1:KLUv_SAVqQAAQjNTVgED_wAFAAAA-9KTo3N0YXRl", // flags
          "BOF3S1:KLUv_SAVqQAAQjNTVgEDAAD_AAAA-9KTo3N0YXRl", // length
          "BOF3S1:KLUv_SAVqQAAQjNTVgEDAAAFAAAA_9KTo3N0YXRl", // CRC
          "BOF3S1:KLUv_aABBBAATAAACAABAPz_ORACAgAQAAIAEAACABAAAgAQAAIAEAACABAAAgAQAAsgAAA", // bomb
          "BOF3S1:A", "BOF3S1:!?", "BOF3S2:aaaa", "BOF3S1:AA=="})
    {
        CHECK(!DecodeSaveString(invalid).has_value());
    }
}

TEST_CASE("save share: compressed card, individual block and indexed bundle")
{
    const auto dir = test_util::MakeTempDir("save-share");
    const auto card = BuildSampleCard();
    const auto path = dir / "card1.mcr";
    CHECK(core::fs::WriteFileAtomic(path, card, nullptr));
    SaveShareTarget target{
        .kind = SaveShareKind::Card, .paths = {path}, .fallback_name = "BASLUS-00422BOF30001"};
    auto text = ExportSaveShare(target).value();
    CHECK(text.starts_with("BOF3S1:"));
    CHECK(text.find_first_of("+/=") == std::string::npos);
    CHECK(text.size() < card.size() / 10);
    CHECK(!DecodeSaveString(text.substr(0, text.size() - 2)).has_value());
    text.insert(12, " \t\r\n");
    CHECK(DecodeSaveString(" " + text + "\n").value().bytes == card);
    auto damaged = card;
    damaged.front() = 0;
    CHECK(!EncodeSaveString(target.kind, damaged).has_value());

    target.kind = SaveShareKind::Slot;
    auto slot = DecodeSaveString(ExportSaveShare(target).value()).value();
    CHECK(slot.bytes.size() == 8320);
    target.paths.front() = dir / "card2.mcr";
    CHECK(ImportSaveShare(target, slot).has_value());
    target.slot = 1;
    CHECK(DecodeSaveString(ExportSaveShare(target).value()).value().bytes == slot.bytes);
    target.slot = 2;
    slot.bytes.erase(slot.bytes.begin(), slot.bytes.begin() + psx::kMemCardFrameSize);
    CHECK(ImportSaveShare(target, slot).has_value());
    CHECK(ExportSaveShare(target).has_value());

    target.kind = SaveShareKind::Bundle;
    target.paths.insert(target.paths.begin(), path);
    auto bundle = DecodeSaveString(ExportSaveShare(target).value()).value();
    CHECK(bundle.bytes.size() == 4 + 2 * (8 + card.size()));
    CHECK(core::fs::WriteFileAtomic(path, damaged, nullptr));
    auto duplicate = bundle;
    duplicate.bytes[12 + card.size()] = 0;
    CHECK(!ImportSaveShare(target, duplicate).has_value());
    CHECK(core::fs::ReadFileBytes(path, nullptr).value() == damaged);
    CHECK(ImportSaveShare(target, bundle).has_value());
    CHECK(core::fs::ReadFileBytes(path, nullptr).value() == card);
    bundle.bytes[1] = 1;
    CHECK(!EncodeSaveString(target.kind, bundle.bytes).has_value());
    for (int i = 3; i <= 8; ++i)
    {
        auto& next = target.paths.emplace_back(dir / std::to_string(i));
        CHECK(core::fs::WriteFileAtomic(next, card, nullptr));
    }
    CHECK(DecodeSaveString(ExportSaveShare(target).value()).value().bytes.front() == 8);
    fs::remove_all(dir);
}

TEST_CASE("save share: raw paste links and restricted schemes")
{
    CHECK(NormalizePasteUrl("https://pastebin.com/id").value() == "https://pastebin.com/raw/id");
    CHECK(NormalizePasteUrl("https://dpaste.org/id/").value() == "https://dpaste.org/id/raw");
    CHECK(NormalizePasteUrl("https://rentry.co/id").value() == "https://rentry.co/id/raw");
    CHECK(NormalizePasteUrl("https://rentry.org/id").value() == "https://rentry.org/id/raw");
    for (auto url :
         {"https://paste.rs/id", "https://gist.githubusercontent.com/user/id/raw/save",
          "https://example.org/save.txt", "http://localhost:8000/save", "http://127.0.0.1/save"})
    {
        CHECK(NormalizePasteUrl(url).value() == url);
    }
    for (auto url : {"http://example.org/save", "http://localhost.invalid/save",
                     "http://127.0.0.1@invalid/save", "file:///save", "gopher://localhost/save",
                     "https://user@example.org/save", "https://example.org/\nsave"})
    {
        CHECK(!NormalizePasteUrl(url).has_value());
    }
}

TEST_CASE("save_cli: format round trips")
{
    static constexpr std::array<RoundTripSpec, 2> kSpecs = {{
        {
            .tag = "bof3-save-cli-toml",
            .exported_name = "slot2.toml",
            .out_mcr_name = "card1_out.mcr",
            .export_slot = 0,
            .import_slot = 2,
            .format = runtime::SaveFormat::TOML,
            .find_zenny = "zenny = 12345",
            .replace_zenny = "zenny = 999999",
            .find_level = "level = 7",
            .replace_level = "level = 42",
            .check_level_and_exp = true,
        },
        {
            .tag = "bof3-save-cli-json",
            .exported_name = "slot2.json",
            .out_mcr_name = "card1_json.mcr",
            .export_slot = 2,
            .import_slot = 1,
            .format = runtime::SaveFormat::JSON,
            .find_zenny = "\"zenny\": 12345",
            .replace_zenny = "\"zenny\": 999999",
            .find_level = "",
            .replace_level = "",
            .check_level_and_exp = false,
        },
    }};
    for (const RoundTripSpec& spec : kSpecs)
    {
        TestFormatRoundTrip(spec);
    }
}

TEST_CASE("save_cli: codec and multi-block hardening")
{
    const auto& codec = bof3::SaveSlotCodec();
    std::vector<std::uint8_t> block(psx::kMemCardBlockSize, 0U);
    int slot = 1;
    std::string filename;
    std::string err;
    CHECK(codec.ImportBlock("slot = 1\nfilename = \"TEST\"\n", runtime::SaveFormat::TOML, block,
                            slot, filename, err));
    CHECK(codec.ImportBlock("{\"slot\": 1, \"filename\": \"TEST\"}", runtime::SaveFormat::JSON,
                            block, slot, filename, err));

    const std::string escaped_json =
        codec.ExportBlock(block, 1, R"(BASLUS-"QUOTED"\01)", runtime::SaveFormat::JSON);
    std::vector<std::uint8_t> decoded(psx::kMemCardBlockSize, 0U);
    int dec_slot = 0;
    std::string dec_name;
    CHECK(codec.ImportBlock(escaped_json, runtime::SaveFormat::JSON, decoded, dec_slot, dec_name,
                            err));
    CHECK(dec_name == "BASLUS-\"QUOTED\"\\01");

    const fs::path dir = test_util::MakeTempDir("bof3-save-cli-multiblock");
    const fs::path mcr = dir / "multi.mcr";
    const fs::path exported = dir / "slot2.toml";
    CHECK(core::fs::WriteFileAtomic(mcr, BuildSampleCard(), &err));
    CHECK(ExportMcrSlot(codec, mcr, exported, 2, runtime::SaveFormat::TOML, err));

    psx::ConfigureMemCards(dir);
    std::vector<std::uint8_t> multi_card;
    psx::FormatBlankMemCard(multi_card);
    psx::WriteMemCardSlotEntry(multi_card, 1, "MULTI-HEAD");
    multi_card[psx::kMemCardFrameSize + 8U] = 1U;
    multi_card[psx::kMemCardFrameSize + 9U] = 0U;
    multi_card[psx::kMemCardFrameSize + 127U] =
        psx::MemCardFrameChecksum(std::span<const std::uint8_t, psx::kMemCardFrameSize>(
            multi_card.data() + psx::kMemCardFrameSize, psx::kMemCardFrameSize));
    std::array<std::uint8_t, psx::kMemCardFrameSize> cont{};
    core::endian::WriteLe32(cont.data(), 0x53U);
    cont[8] = 0xFFU;
    cont[9] = 0xFFU;
    cont[127] = psx::MemCardFrameChecksum(cont);
    std::ranges::copy(cont, multi_card.begin() + (2 * psx::kMemCardFrameSize));
    CHECK(core::fs::WriteFileAtomic(mcr, multi_card, &err));
    CHECK(!ImportMcrSlot(codec, mcr, exported, 1, runtime::SaveFormat::TOML, err));
    CHECK(!ImportMcrSlot(codec, mcr, exported, 2, runtime::SaveFormat::TOML, err));
    psx::ConfigureMemCards({});
    fs::remove_all(dir);
}

TEST_CASE("save_cli: codec bounds and lz4")
{
    const auto& codec = bof3::SaveSlotCodec();
    std::vector<std::uint8_t> short_block(16U, 0U);
    int slot = 1;
    std::string filename;
    std::string err;
    CHECK(!codec.ImportBlock("slot = 1\nfilename = \"TEST\"\n", runtime::SaveFormat::TOML,
                             short_block, slot, filename, err));

    std::vector<std::uint8_t> block(psx::kMemCardBlockSize, 0U);
    CHECK(!codec.ImportBlock("slot = 1\nfilename = \"TEST\"\nlevel = 300\n",
                             runtime::SaveFormat::TOML, block, slot, filename, err));
    CHECK(!codec.ImportBlock("slot = 1\nfilename = \"TEST\"\nzenny = -1\n",
                             runtime::SaveFormat::TOML, block, slot, filename, err));

    Options bad_slot_opts;
    bad_slot_opts.save_mcr = "card1.mcr";
    bad_slot_opts.save_io = "out.toml";
    bad_slot_opts.save_slot = -1;
    CHECK(RunSaveCli(bad_slot_opts, &codec, "export-save") != 0);

    Options bad_fmt_opts = bad_slot_opts;
    bad_fmt_opts.save_slot = 1;
    bad_fmt_opts.save_format = "yaml";
    CHECK(RunSaveCli(bad_fmt_opts, &codec, "export-save") != 0);

    runtime::Lz4DeltaCodec lz4;
    std::vector<std::uint8_t> compressed;
    std::vector<std::uint8_t> restored;
    CHECK(lz4.Compress({}, compressed));
    CHECK(runtime::Lz4DeltaCodec::Decompress(compressed, restored));
    CHECK(restored.empty());

    constexpr std::size_t kPayloadSize = 1024U;
    constexpr std::size_t kTinyCap = 64U;
    std::vector<std::uint8_t> payload(kPayloadSize, 0x5AU);
    CHECK(lz4.Compress(payload, compressed));
    CHECK(!runtime::Lz4DeltaCodec::Decompress(compressed, restored, kTinyCap));
    CHECK(runtime::Lz4DeltaCodec::Decompress(compressed, restored, kPayloadSize));
    CHECK(restored == payload);
}

void VerifyClassicStoreFile(const fs::path& path, const std::vector<std::uint8_t>& block)
{
    auto store = runtime::MakeSaveStore(runtime::SaveBackendKind::ClassicMemCard, path);
    CHECK(store != nullptr);
    if (!store)
    {
        return;
    }
    CHECK(store->Kind() == runtime::SaveBackendKind::ClassicMemCard);
    CHECK_FALSE(store->SupportsExtensions());
    CHECK(store->MaxSlots() == psx::kMemCardSlotCount);

    runtime::SaveRecord rec;
    rec.meta.slot_id = "1";
    rec.meta.ps1_filename = std::string(runtime::kDefaultRetailPs1Filename);
    rec.retail_payload = block;
    CHECK(store->SaveSlot(rec).has_value());

    const auto loaded = store->LoadSlot("1");
    CHECK(loaded.has_value());
    if (loaded)
    {
        CHECK(loaded->retail_payload == block);
        CHECK(loaded->meta.ps1_filename == runtime::kDefaultRetailPs1Filename);
    }
    CHECK(store->LoadSlot(runtime::kDefaultRetailPs1Filename).has_value());

    rec.UpsertSection({.id = "mod.extra", .schema_version = 1U, .payload = {1U, 2U}});
    const auto ext_err = store->SaveSlot(rec);
    CHECK_FALSE(ext_err.has_value());
    if (!ext_err)
    {
        CHECK(ext_err.error().code == runtime::SaveStoreErrorCode::UnsupportedFeature);
    }
    CHECK(store->DeleteSlot("1").has_value());
    const auto listed = store->ListSlots();
    CHECK(listed.has_value());
    if (listed)
    {
        CHECK(listed->empty());
    }
}

TEST_CASE("save_store: classic PS1 memcard parity across .mcr, .mcd, and .srm")
{
    const fs::path dir = test_util::MakeTempDir("save_store_classic");
    const std::vector<std::uint8_t> block(psx::kMemCardBlockSize, 0x42U);
    for (const char* filename : {"slot.mcr", "duck.mcd", "retro.srm"})
    {
        VerifyClassicStoreFile(dir / filename, block);
    }
    const fs::path corrupt = dir / "corrupt.mcr";
    CHECK(core::fs::WriteFileAtomic(corrupt, std::vector<std::uint8_t>(64U, 0U)));
    const runtime::ClassicMemCardSaveStore bad_store(corrupt);
    const auto bad_list = bad_store.ListSlots();
    CHECK_FALSE(bad_list.has_value());
    if (!bad_list)
    {
        CHECK(bad_list.error().code == runtime::SaveStoreErrorCode::CorruptData);
    }
    fs::remove_all(dir);
}

void VerifyModernTrickyKey(runtime::ISaveStore& store, const char* key)
{
    runtime::SaveRecord rec;
    rec.meta.slot_id = key;
    rec.meta.ps1_filename = std::string(runtime::kDefaultRetailPs1Filename);
    rec.meta.title = key;
    rec.meta.game_id = "BOF3-ENHANCED";
    rec.meta.attributes.emplace_back("region", "NTSC-U");
    rec.retail_payload = std::vector<std::uint8_t>(32U, 0xABU);
    rec.UpsertSection({.id = "enhanced.core", .schema_version = 2U, .payload = {9U, 8U}});
    rec.UpsertSection({.id = "mod.my_mod", .schema_version = 1U, .payload = {7U}});
    rec.UpsertSection({.id = "mod.my_mod", .schema_version = 3U, .payload = {6U, 5U}});
    CHECK(store.SaveSlot(rec).has_value());
    auto loaded = store.LoadSlot(key);
    CHECK(loaded.has_value());
    if (!loaded)
    {
        return;
    }
    CHECK(loaded->meta.title == key);
    const auto* sec = loaded->FindSection("mod.my_mod");
    CHECK(sec != nullptr);
    if (sec != nullptr)
    {
        CHECK(sec->schema_version == 3U);
        CHECK(sec->payload == std::vector<std::uint8_t>{6U, 5U});
    }
    CHECK(loaded->RemoveSection("mod.my_mod"));
    CHECK(loaded->FindSection("mod.my_mod") == nullptr);
}

TEST_CASE("save_store: modern backend supports unlimited slots, UTF-8, and sections")
{
    const fs::path dir = test_util::MakeTempDir("save_store_modern");
    auto store = runtime::MakeSaveStore(runtime::SaveBackendKind::ModernContainer, dir);
    CHECK(store != nullptr);
    if (!store)
    {
        fs::remove_all(dir);
        return;
    }
    CHECK(store->SupportsExtensions());
    CHECK_FALSE(store->MaxSlots().has_value());

    for (int i = 0; i < 25; ++i)
    {
        runtime::SaveRecord rec;
        rec.meta.slot_id = "slot-" + std::to_string(i);
        rec.meta.title = "Save #" + std::to_string(i);
        rec.retail_payload = {static_cast<std::uint8_t>(i)};
        CHECK(store->SaveSlot(rec).has_value());
    }
    const auto listed = store->ListSlots();
    CHECK(listed.has_value());
    if (listed)
    {
        CHECK(listed->size() == 25U);
    }
    for (const char* tricky : {"CON", "NUL", "../escape", "ryu-\xE7\xAB\x9C save"})
    {
        VerifyModernTrickyKey(*store, tricky);
    }
    fs::remove_all(dir);
}

TEST_CASE("save_store: modern checksum, truncation, and lossless memcard interop")
{
    const fs::path dir = test_util::MakeTempDir("save_store_interop");
    const fs::path src_mcr = dir / "source.mcr";
    const fs::path dst_mcr = dir / "exported.mcr";

    std::vector<std::uint8_t> card;
    psx::FormatBlankMemCard(card);
    std::vector<std::uint8_t> save1(psx::kMemCardBlockSize, 0x12U);
    save1[0] = 'S';
    const std::vector<std::uint8_t> save2(psx::kMemCardBlockSize + 100U, 0x34U);
    CHECK(psx::WriteMemCardSlotPayload(card, 1, "BASLUS-00422BOF301", save1));
    CHECK(psx::WriteMemCardSlotPayload(card, 2, "BASLUS-00422MULTI", save2));
    CHECK(core::fs::WriteFileAtomic(src_mcr, card));

    runtime::ModernSaveStore modern(dir / "modern");
    const auto imported = runtime::ImportMemCardToStore(src_mcr, modern, "mcr-");
    CHECK(imported.has_value());
    if (!imported)
    {
        fs::remove_all(dir);
        return;
    }
    CHECK(*imported == 2U);

    runtime::ClassicMemCardSaveStore classic(src_mcr);
    CHECK(runtime::MoveSaveSlot(classic, "2", classic, "BASLUS-00422MULTI").has_value());
    CHECK(classic.LoadSlot("2").has_value());

    auto rec = modern.LoadSlot("mcr-1");
    CHECK(rec.has_value());
    if (!rec)
    {
        fs::remove_all(dir);
        return;
    }
    rec->UpsertSection({.id = "dlc.quest", .schema_version = 1U, .payload = {0xDEU, 0xADU}});
    CHECK(modern.SaveSlot(*rec).has_value());

    auto wire = runtime::SerializeModernSave(*rec);
    CHECK(wire.has_value());
    if (wire)
    {
        CHECK_FALSE(runtime::DeserializeModernSave(std::span(*wire).first(10U)).has_value());
        wire->back() ^= 0xFFU;
        const auto tampered = runtime::DeserializeModernSave(*wire);
        CHECK_FALSE(tampered.has_value());
        if (!tampered)
        {
            CHECK(tampered.error().code == runtime::SaveStoreErrorCode::ChecksumMismatch);
        }
    }

    CHECK(core::fs::WriteFileAtomic(dst_mcr, card));
    CHECK(runtime::ExportRetailSliceToMemCard(modern, "mcr-1", dst_mcr, 4).has_value());
    const runtime::ClassicMemCardSaveStore exported_store(dst_mcr);
    const auto exported = exported_store.LoadSlot("4");
    CHECK(exported.has_value());
    if (exported)
    {
        CHECK(exported->retail_payload == save1);
        CHECK(exported->meta.ps1_filename == "BASLUS-00422BOF301");
    }
    CHECK(exported_store.LoadSlot("2").has_value());
    CHECK(modern.DeleteSlot("mcr-1").has_value());
    const auto missing = modern.LoadSlot("mcr-1");
    CHECK_FALSE(missing.has_value());
    if (!missing)
    {
        CHECK(missing.error().code == runtime::SaveStoreErrorCode::NotFound);
    }
    fs::remove_all(dir);
}

runtime::SaveRecord MakeRichPreviewRecord(std::string_view slot_id, std::string_view area,
                                          std::int64_t currency)
{
    constexpr std::int64_t kHighLevel = 300;
    constexpr std::int64_t kHighHp = 12500;
    constexpr std::uint64_t kPlaytimeMs = 36'610'000ULL;
    runtime::SaveRecord rec;
    rec.meta.slot_id = std::string(slot_id);
    rec.meta.ps1_filename = std::string(runtime::kDefaultRetailPs1Filename);
    rec.meta.title = "Rich Slot";
    rec.meta.game_id = "BOF3-ENHANCED";
    rec.meta.playtime_ms = kPlaytimeMs;
    rec.meta.preview.area = std::string(area);
    rec.meta.preview.currency = currency;
    for (int i = 0; i < 5; ++i)
    {
        rec.meta.preview.party.push_back(runtime::SavePartyMemberPreview{
            .name = "Hero" + std::to_string(i + 1),
            .level = kHighLevel + i,
            .hp = kHighHp + i,
            .max_hp = kHighHp + 100 + i,
        });
    }
    rec.meta.preview.mod_badges = {"hard-mode", "extra-dragons", "hd-ui"};
    rec.retail_payload = {0x11U, 0x22U, 0x33U};
    return rec;
}

void CheckRichPreview(const runtime::SaveMetadata& meta, std::string_view area,
                      std::int64_t currency)
{
    CHECK(meta.playtime_ms == 36'610'000ULL);
    CHECK(meta.preview.area == area);
    CHECK(meta.preview.currency == currency);
    CHECK(meta.preview.party.size() == 5U);
    if (meta.preview.party.size() == 5U)
    {
        CHECK(meta.preview.party[0].name == "Hero1");
        CHECK(meta.preview.party[0].level == 300);
        CHECK(meta.preview.party[4].level == 304);
        CHECK(meta.preview.party[4].max_hp == 12604);
    }
    CHECK(meta.preview.mod_badges.size() == 3U);
    if (meta.preview.mod_badges.size() == 3U)
    {
        CHECK(meta.preview.mod_badges[1] == "extra-dragons");
    }
}

TEST_CASE("save_store: rich preview metadata round-trips through LoadSlot and ListSlots")
{
    const fs::path dir = test_util::MakeTempDir("save_store_preview");
    runtime::ModernSaveStore store(dir);
    constexpr std::int64_t kHugeZenny = 5'000'000'000LL;
    const std::string utf8_area = "Caer Xhan \xE2\x98\x85 Sky";
    CHECK(store.SaveSlot(MakeRichPreviewRecord("rich-1", utf8_area, kHugeZenny)).has_value());

    const auto loaded = store.LoadSlot("rich-1");
    CHECK(loaded.has_value());
    if (loaded)
    {
        CheckRichPreview(loaded->meta, utf8_area, kHugeZenny);
    }
    const auto listed = store.ListSlots();
    CHECK(listed.has_value());
    if (listed && listed->size() == 1U)
    {
        CheckRichPreview((*listed)[0].meta, utf8_area, kHugeZenny);
    }
    fs::remove_all(dir);
}

void VerifySwapAndRollback(runtime::ModernSaveStore& store_a, runtime::ModernSaveStore& store_b,
                           const fs::path& dir, const runtime::BackupOptions& backup)
{
    CHECK(runtime::SwapSaveSlots(store_a, "slot-a", store_b, "slot-b", backup).has_value());
    const auto after_a = store_a.LoadSlot("slot-a");
    const auto after_b = store_b.LoadSlot("slot-b");
    CHECK(after_a.has_value());
    CHECK(after_b.has_value());
    if (after_a && after_b)
    {
        CHECK(after_a->meta.title == "B");
        CHECK(after_b->meta.title == "A");
    }

    runtime::ClassicMemCardSaveStore classic(dir / "rollback.mcr");
    runtime::SaveRecord classic_rec;
    classic_rec.meta.slot_id = "1";
    classic_rec.meta.ps1_filename = std::string(runtime::kDefaultRetailPs1Filename);
    classic_rec.retail_payload = std::vector<std::uint8_t>(psx::kMemCardBlockSize, 0x77U);
    CHECK(classic.SaveSlot(classic_rec).has_value());

    runtime::SaveRecord ext_rec = MakeRichPreviewRecord("ext", "Wyndia", 100);
    ext_rec.UpsertSection({.id = "mod.only", .schema_version = 1U, .payload = {1U}});
    CHECK(store_a.SaveSlot(ext_rec).has_value());

    const auto fail_swap = runtime::SwapSaveSlots(store_a, "ext", classic, "1");
    CHECK_FALSE(fail_swap.has_value());
    if (!fail_swap)
    {
        CHECK(fail_swap.error().code == runtime::SaveStoreErrorCode::UnsupportedFeature);
    }
    const auto rolled_back = store_a.LoadSlot("ext");
    CHECK(rolled_back.has_value());
    if (rolled_back)
    {
        CHECK(rolled_back->FindSection("mod.only") != nullptr);
    }
}

TEST_CASE("save_store: copy, move, swap with rollback, and delete with backup")
{
    const fs::path dir = test_util::MakeTempDir("save_store_ops");
    runtime::ModernSaveStore store_a(dir / "card_a");
    runtime::ModernSaveStore store_b(dir / "card_b");
    const runtime::BackupOptions backup{.backup_dir = dir / "backups"};

    runtime::SaveRecord rec_a = MakeRichPreviewRecord("slot-a", "Cedar", 111);
    rec_a.meta.title = "A";
    runtime::SaveRecord rec_b = MakeRichPreviewRecord("slot-b", "Myria", 222);
    rec_b.meta.title = "B";
    CHECK(store_a.SaveSlot(rec_a).has_value());
    CHECK(store_b.SaveSlot(rec_b).has_value());

    CHECK(runtime::CopySaveSlot(store_a, "slot-a", store_b, "slot-b", backup).has_value());
    const auto overwritten = store_b.LoadSlot("slot-b");
    CHECK(overwritten.has_value());
    if (overwritten)
    {
        CHECK(overwritten->meta.title == "A");
    }
    CHECK(store_b.SaveSlot(rec_b).has_value());

    CHECK(runtime::MoveSaveSlot(store_a, "slot-a", store_a, "slot-moved", backup).has_value());
    CHECK_FALSE(store_a.LoadSlot("slot-a").has_value());
    CHECK(runtime::MoveSaveSlot(store_a, "slot-moved", store_a, "slot-a", backup).has_value());

    runtime::ModernSaveStore reopened(store_a.RootDir() / ".");
    CHECK(runtime::MoveSaveSlot(store_a, "slot-a", reopened, "slot-a").has_value());
    CHECK(store_a.LoadSlot("slot-a").has_value());

    VerifySwapAndRollback(store_a, store_b, dir, backup);

    const auto bak_path = runtime::DeleteSaveSlotWithBackup(store_b, "slot-b", backup);
    CHECK(bak_path.has_value());
    CHECK_FALSE(store_b.LoadSlot("slot-b").has_value());
    if (bak_path)
    {
        const auto bak_bytes = core::fs::ReadFileBytes(*bak_path);
        CHECK(bak_bytes.has_value());
        if (bak_bytes)
        {
            const auto restored = runtime::DeserializeModernSave(*bak_bytes);
            CHECK(restored.has_value());
            if (restored)
            {
                CHECK(restored->meta.title == "A");
                CHECK(store_b.SaveSlot(*restored).has_value());
            }
        }
    }
    CHECK(store_b.LoadSlot("slot-b").has_value());
    fs::remove_all(dir);
}

TEST_CASE("save_store: unlimited modern card discovery and creation")
{
    const fs::path dir = test_util::MakeTempDir("save_store_cards");
    for (int i = 0; i < 25; ++i)
    {
        const std::string name = "card-" + std::to_string(i);
        CHECK(runtime::CreateModernCardStore(dir, name).has_value());
    }
    CHECK_FALSE(runtime::CreateModernCardStore(dir, "../escape").has_value());
    CHECK_FALSE(runtime::CreateModernCardStore(dir, "card-0").has_value());

    runtime::ModernSaveStore legacy_card(dir / "no-marker-card");
    CHECK(legacy_card.SaveSlot(MakeRichPreviewRecord("s1", "Windia", 42)).has_value());
    CHECK(fs::create_directories(dir / "unrelated-empty-dir"));

    const auto cards = runtime::ListModernCardStores(dir);
    CHECK(cards.has_value());
    if (cards)
    {
        CHECK(cards->size() == 26U);
    }
    fs::remove_all(dir);
}

TEST_CASE("save_store: ListSlots reads header only and NextBackupPath tracks max index")
{
    const fs::path dir = test_util::MakeTempDir("save_store_header_backup");
    const fs::path store_dir = dir / "slots";
    const fs::path bak_dir = dir / "backups";
    CHECK(fs::create_directories(bak_dir));
    runtime::ModernSaveStore store(store_dir);

    runtime::SaveRecord large = MakeRichPreviewRecord("large", "Wyndia", 777);
    large.retail_payload.assign(128U * 1024U, 0x5AU);
    large.UpsertSection({.id = "mod.a", .schema_version = 1U, .payload = {1U, 2U}});
    large.UpsertSection({.id = "mod.b", .schema_version = 2U, .payload = {3U}});
    CHECK(store.SaveSlot(large).has_value());
    const std::string stem = "slot_6c61726765"; // hex("large")
    CHECK(fs::copy_file(store_dir / (stem + ".bof3save"), store_dir / "slot_78.bof3save"));
    const auto wrong_slot = store.LoadSlot("x");
    CHECK((!wrong_slot && wrong_slot.error().code == runtime::SaveStoreErrorCode::CorruptData));

    runtime::SaveRecord bad_hash = MakeRichPreviewRecord("bad-hash", "Desert", 99);
    bad_hash.retail_payload.assign(16U * 1024U, 0x33U);
    CHECK(store.SaveSlot(bad_hash).has_value());
    // Flip a payload byte so LoadSlot rejects SHA-256 while ListSlots still lists header metadata.
    fs::path bad_hash_path;
    for (const auto& entry : fs::directory_iterator(store_dir))
    {
        if (entry.path().filename().string().find("6261642d68617368") != std::string::npos)
        {
            bad_hash_path = entry.path();
        }
    }
    CHECK_FALSE(bad_hash_path.empty());
    auto tampered = core::fs::ReadFileBytes(bad_hash_path);
    CHECK(tampered.has_value());
    if (tampered)
    {
        // Flip a retail payload byte (before the trailing 8-byte section_count).
        (*tampered)[tampered->size() - 16U] ^= 0xFFU;
        CHECK(core::fs::WriteFileAtomic(bad_hash_path, *tampered));
    }
    const auto loaded_bad = store.LoadSlot("bad-hash");
    CHECK_FALSE(loaded_bad.has_value());
    if (!loaded_bad)
    {
        CHECK(loaded_bad.error().code == runtime::SaveStoreErrorCode::ChecksumMismatch);
    }

    // Metadata exceeding the initial 4 KiB stack prefix should grow and succeed.
    runtime::SaveRecord long_meta = MakeRichPreviewRecord("long-meta", "Myria", 555);
    long_meta.meta.title.assign(10U * 1024U, 'T');
    long_meta.retail_payload.assign(8U * 1024U, 0x22U);
    long_meta.UpsertSection({.id = "mod.c", .schema_version = 1U, .payload = {}});
    CHECK(store.SaveSlot(long_meta).has_value());

    // Corrupt header, truncated file, and out-of-bounds retail_len must be skipped.
    CHECK(core::fs::WriteFileAtomic(store_dir / "bad_magic.bof3save",
                                    std::vector<std::uint8_t>(64U, 0xAAU)));
    CHECK(
        core::fs::WriteFileAtomic(store_dir / "tiny.bof3save", std::vector<std::uint8_t>(8U, 0U)));
    auto bad_len = runtime::SerializeModernSave(large);
    CHECK(bad_len.has_value());
    if (bad_len)
    {
        // Truncate right after metadata + retail_len + 4 bytes so section_count cannot fit.
        bad_len->resize(1024U);
        CHECK(core::fs::WriteFileAtomic(store_dir / "truncated_payload.bof3save", *bad_len));
    }

    CHECK(runtime::BackupSaveSlot(store, "large", {.backup_dir = store_dir}).has_value());
    const auto listed = store.ListSlots();
    CHECK(listed.has_value());
    if (listed)
    {
        CHECK(listed->size() == 3U);
        if (listed->size() == 3U)
        {
            CHECK((*listed)[0].meta.slot_id == "bad-hash");
            CHECK((*listed)[0].retail_bytes == 16U * 1024U);
            CHECK((*listed)[0].section_count == 0U);
            CHECK((*listed)[1].meta.slot_id == "large");
            CHECK((*listed)[1].retail_bytes == 128U * 1024U);
            CHECK((*listed)[1].section_count == 2U);
            CHECK((*listed)[2].meta.slot_id == "long-meta");
            CHECK((*listed)[2].meta.title.size() == 10U * 1024U);
            CHECK((*listed)[2].retail_bytes == 8U * 1024U);
            CHECK((*listed)[2].section_count == 1U);
        }
    }

    // Sparse backup indices plus malformed and unrelated names must advance past max numeric index.
    const std::vector<std::uint8_t> stub = {0U};
    CHECK(core::fs::WriteFileAtomic(bak_dir / (stem + ".bak.1.bof3save"), stub));
    CHECK(core::fs::WriteFileAtomic(bak_dir / (stem + ".bak.1000.bof3save"), stub));
    CHECK(core::fs::WriteFileAtomic(bak_dir / (stem + ".bak.01.bof3save"), stub));
    CHECK(core::fs::WriteFileAtomic(bak_dir / (stem + ".bak.09999.bof3save"), stub));
    CHECK(core::fs::WriteFileAtomic(bak_dir / (stem + ".bak.abc.bof3save"), stub));
    CHECK(core::fs::WriteFileAtomic(bak_dir / "slot_6f74686572.bak.5000.bof3save", stub));

    const auto bak_path = runtime::BackupSaveSlot(store, "large", {.backup_dir = bak_dir});
    CHECK(bak_path.has_value());
    if (bak_path)
    {
        CHECK(bak_path->filename() == stem + ".bak.1001.bof3save");
    }
    fs::remove_all(dir);
}

} // namespace
} // namespace engine::test
